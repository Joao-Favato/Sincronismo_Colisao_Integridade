#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/util.h>

#include <stdint.h>
#include <stdbool.h>

/* =====================================================
 * CONFIGURACOES
 * ===================================================== */

#define TEMPO_CICLO_MS        5000
#define TEMPO_DEBOUNCE_MS       30
#define TEMPO_TRANSMISSAO_MS   200
#define TEMPO_TIMEOUT_RX_MS   1000
#define TEMPO_TOLERANCIA_COLISAO_MS 450


/* Protocolo de 1 byte na UART para resposta rapida */
#define MSG_TX      'T'
#define MSG_COLISAO 'C'

/* =====================================================
 * LED RGB (FRDM-KL25Z: led0=verde, led1=azul, led2=vermelho)
 * ===================================================== */

static const struct gpio_dt_spec led_verde =
    GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

static const struct gpio_dt_spec led_azul =
    GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);

static const struct gpio_dt_spec led_vermelho =
    GPIO_DT_SPEC_GET(DT_ALIAS(led2), gpios);

/* =====================================================
 * BOTAO EXTERNO COMPARTILHADO (PTD4 - ativo em nivel baixo)
 * ===================================================== */

static const struct gpio_dt_spec botao =
    GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), sync_gpios);

/* =====================================================
 * UART0 (PTA1 = RX, PTA2 = TX)
 * ===================================================== */

static const struct device *uart =
    DEVICE_DT_GET(DT_NODELABEL(uart0));

/* =====================================================
 * ESTADOS E VARIAVEIS GLOBAIS
 * ===================================================== */

enum estado_sistema {
    ESTADO_IDLE,
    ESTADO_TRANSMISSOR,
    ESTADO_RECEPTOR,
    ESTADO_COLISAO
};

static enum estado_sistema estado = ESTADO_IDLE;
static bool papel_inicial_tx = false;

static int64_t instante_inicio = 0;
static int64_t ultimo_rx_valido = 0;


/* =====================================================
 * CONTROLE DOS LEDS
 * ===================================================== */

static void led_set(bool vermelho, bool verde, bool azul)
{
    gpio_pin_set_dt(&led_vermelho, vermelho);
    gpio_pin_set_dt(&led_verde, verde);
    gpio_pin_set_dt(&led_azul, azul);
}

static void atualizar_led(void)
{
    switch (estado) {
    case ESTADO_IDLE:
        /* Branco */
        led_set(1, 1, 1);
        break;

    case ESTADO_TRANSMISSOR:
        /* Verde */
        led_set(0, 1, 0);
        break;

    case ESTADO_RECEPTOR:
        /* Vermelho */
        led_set(1, 0, 0);
        break;

    case ESTADO_COLISAO:
        /* Azul escuro */
        led_set(0, 0, 1);
        break;
    }
}

/* =====================================================
 * INICIALIZACAO DOS PERIFERICOS
 * ===================================================== */

static int inicializar_gpio(void)
{
    if (!gpio_is_ready_dt(&led_vermelho) ||
        !gpio_is_ready_dt(&led_verde) ||
        !gpio_is_ready_dt(&led_azul) ||
        !gpio_is_ready_dt(&botao)) {
        return -1;
    }

    if (gpio_pin_configure_dt(&led_vermelho, GPIO_OUTPUT_INACTIVE) < 0 ||
        gpio_pin_configure_dt(&led_verde, GPIO_OUTPUT_INACTIVE) < 0 ||
        gpio_pin_configure_dt(&led_azul, GPIO_OUTPUT_INACTIVE) < 0 ||
        gpio_pin_configure_dt(&botao, GPIO_INPUT) < 0) {
        return -1;
    }

    return 0;
}

static int inicializar_uart(void)
{
    if (!device_is_ready(uart)) {
        return -1;
    }

    return 0;
}

/* Descarta bytes residuais no buffer de recepcao */
static void limpar_buffer_uart(void)
{
    unsigned char lixo;
    while (uart_poll_in(uart, &lixo) == 0) {
        /* esvazia FIFO */
    }
}

/* =====================================================
 * DETECCAO DO BOTAO
 * ===================================================== */

static bool botao_pressionado(void)
{
    return (gpio_pin_get_dt(&botao) == 1);
}

static bool aguardar_botao(void)
{
    if (!botao_pressionado()) {
        return false;
    }

    k_msleep(TEMPO_DEBOUNCE_MS);

    if (!botao_pressionado()) {
        return false;
    }

    /* Aguarda liberacao do botao */
    while (botao_pressionado()) {
        k_msleep(10);
    }

    return true;
}

/* =====================================================
 * GERENCIAMENTO DE ESTADOS E COLISAO
 * ===================================================== */

static void entrar_em_colisao(void)
{
    if (estado == ESTADO_COLISAO) {
        return;
    }

    estado = ESTADO_COLISAO;
    atualizar_led();

    /* Avisa imediatamente a outra placa */
    uart_poll_out(uart, MSG_COLISAO);
}

static void iniciar_sincronismo(void)
{
    limpar_buffer_uart();

    instante_inicio = k_uptime_get();
    ultimo_rx_valido = instante_inicio;

    /*
     * Mesmo codigo em ambas as placas: usa o bit menos significativo
     * do contador de ciclos de hardware no momento do aperto do botao.
     */
    papel_inicial_tx = ((k_cycle_get_32() & 1U) == 0U);

    estado = papel_inicial_tx ? ESTADO_TRANSMISSOR : ESTADO_RECEPTOR;
    atualizar_led();
}

static void atualizar_estado(void)
{
    if (estado == ESTADO_COLISAO) {
        return;
    }

    int64_t agora = k_uptime_get();
    int64_t tempo_decorrido = agora - instante_inicio;
    uint32_t ciclo = (uint32_t)(tempo_decorrido / TEMPO_CICLO_MS);

    bool ciclo_par = ((ciclo % 2U) == 0U);
    bool deve_transmitir = ciclo_par ? papel_inicial_tx : !papel_inicial_tx;

    enum estado_sistema novo_estado =
        deve_transmitir ? ESTADO_TRANSMISSOR : ESTADO_RECEPTOR;

    if (novo_estado != estado) {
        estado = novo_estado;
        limpar_buffer_uart();

        if (estado == ESTADO_RECEPTOR) {
            ultimo_rx_valido = agora;
        }

        atualizar_led();
    }
}

/* =====================================================
 * COMUNICACAO UART E DETECCAO DE COLISAO
 * ===================================================== */

static void processar_transmissor(int64_t *ultima_transmissao)
{
    int64_t agora = k_uptime_get();
    unsigned char caractere;
    int64_t inicio_conflito_tx = 0;
    
    /* 1. Verifica se a outra placa tambem esta transmitindo (Colisao TX-TX) */
    while (uart_poll_in(uart, &caractere) == 0) {
        if (caractere == MSG_COLISAO) {
            /* Aviso explicito da outra placa: colisao imediata */
            entrar_em_colisao();
            return;
        }

        if (caractere == MSG_TX) {
            if (inicio_conflito_tx == 0) {
                /* Primeiro 'T' inesperado: inicia a contagem de tolerancia */
                inicio_conflito_tx = agora;
            } else if ((agora - inicio_conflito_tx) >= TEMPO_TOLERANCIA_COLISAO_MS) {
                /* Continuou recebendo 'T' apos a tolerancia: colisao real */
                entrar_em_colisao();
                return;
            }
        }
    }

    /* Se passou muito tempo sem novos 'T' inesperados, era so ruido de transicao */
    if (inicio_conflito_tx != 0 &&
        (agora - inicio_conflito_tx) > (TEMPO_TOLERANCIA_COLISAO_MS + TEMPO_TRANSMISSAO_MS)) {
        inicio_conflito_tx = 0;
    }

    /* 2. Envia sinal de transmissao periodicamente */
    if ((agora - *ultima_transmissao) >= TEMPO_TRANSMISSAO_MS) {
        uart_poll_out(uart, MSG_TX);
        *ultima_transmissao = agora;
    }
}

static void processar_receptor(void)
{
    int64_t agora = k_uptime_get();
    unsigned char caractere;

    /* 1. Le dados recebidos pela UART */
    while (uart_poll_in(uart, &caractere) == 0) {
        if (caractere == MSG_COLISAO) {
            entrar_em_colisao();
            return;
        }
        if (caractere == MSG_TX) {
            ultimo_rx_valido = agora;
        }
    }

    /* 2. Se nao recebeu nada dentro do timeout, ambas estao em RX (Colisao RX-RX) */
    if ((agora - ultimo_rx_valido) >= TEMPO_TIMEOUT_RX_MS) {
        entrar_em_colisao();
    }
}

/* =====================================================
 * PROGRAMA PRINCIPAL
 * ===================================================== */

int main(void)
{
    if (inicializar_gpio() != 0 || inicializar_uart() != 0) {
        return 0;
    }

    /* Estado inicial: LED branco */
    estado = ESTADO_IDLE;
    atualizar_led();

    /* Aguarda acionamento do botao na protoboard */
    while (estado == ESTADO_IDLE) {
        if (aguardar_botao()) {
            iniciar_sincronismo();
            break;
        }
        k_msleep(10);
    }

    int64_t ultima_transmissao = 0;

    /* Loop principal */
    while (1) {
        atualizar_estado();

        switch (estado) {
        case ESTADO_TRANSMISSOR:
            processar_transmissor(&ultima_transmissao);
            break;

        case ESTADO_RECEPTOR:
            processar_receptor();
            break;

        case ESTADO_COLISAO:
            /* Mantem aviso de colisao periodicamente para garantir sincronia do LED azul */
            if ((k_uptime_get() - ultima_transmissao) >= TEMPO_TRANSMISSAO_MS) {
                uart_poll_out(uart, MSG_COLISAO);
                ultima_transmissao = k_uptime_get();
            }
            break;

        default:
            break;
        }

        k_msleep(5);
    }

    return 0;
}