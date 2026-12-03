
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/util.h>

#include <stdint.h>
#include <stdbool.h>

/* =====================================================
 * IDENTIFICACAO DA PLACA
 * ===================================================== */

#ifndef DEVICE_ID
#define DEVICE_ID 0
#endif

#if (DEVICE_ID != 0) && (DEVICE_ID != 1)
#error "DEVICE_ID deve ser 0 (A) ou 1 (B)"
#endif

#define PLACA_A 0
#define PLACA_B 1

/* =====================================================
 * CONFIGURACOES
 * ===================================================== */

#define TEMPO_CICLO_MS       5000
#define TEMPO_DEBOUNCE_MS      30
#define TEMPO_TRANSMISSAO_MS  200

/* =====================================================
 * LED RGB
 *
 * No DTS da FRDM-KL25Z:
 * led0 = verde
 * led1 = azul
 * led2 = vermelho
 * ===================================================== */

static const struct gpio_dt_spec led_verde =
    GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

static const struct gpio_dt_spec led_azul =
    GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);

static const struct gpio_dt_spec led_vermelho =
    GPIO_DT_SPEC_GET(DT_ALIAS(led2), gpios);

/* =====================================================
 * BOTAO EXTERNO COMPARTILHADO
 * PTD4 - ativo em nivel baixo
 * ===================================================== */

static const struct gpio_dt_spec botao =
    GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), sync_gpios);

/* =====================================================
 * UART0
 * PTA1 = RX
 * PTA2 = TX
 * ===================================================== */

static const struct device *uart =
    DEVICE_DT_GET(DT_NODELABEL(uart0));

/* =====================================================
 * ESTADOS
 * ===================================================== */

enum estado_sistema {
    ESTADO_IDLE,
    ESTADO_TRANSMISSOR,
    ESTADO_RECEPTOR
};

static enum estado_sistema estado = ESTADO_IDLE;

static int64_t instante_inicio = 0;
static uint32_t mensagens_recebidas = 0;

/* =====================================================
 * CONTROLE DOS LEDS
 * ===================================================== */

static void led_set(bool vermelho,
                    bool verde,
                    bool azul)
{
    gpio_pin_set_dt(&led_vermelho, vermelho);
    gpio_pin_set_dt(&led_verde, verde);
    gpio_pin_set_dt(&led_azul, azul);
}

static void atualizar_led(void)
{
    switch (estado) {

    case ESTADO_IDLE:
        /* Branco: RGB ligado */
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
    }
}

/* =====================================================
 * INICIALIZACAO DOS GPIOs
 * ===================================================== */

static int inicializar_gpio(void)
{
    if (!gpio_is_ready_dt(&led_vermelho) ||
        !gpio_is_ready_dt(&led_verde) ||
        !gpio_is_ready_dt(&led_azul) ||
        !gpio_is_ready_dt(&botao)) {
        return -1;
    }

    if (gpio_pin_configure_dt(&led_vermelho,
                              GPIO_OUTPUT_INACTIVE) < 0)
        return -1;

    if (gpio_pin_configure_dt(&led_verde,
                              GPIO_OUTPUT_INACTIVE) < 0)
        return -1;

    if (gpio_pin_configure_dt(&led_azul,
                              GPIO_OUTPUT_INACTIVE) < 0)
        return -1;

    if (gpio_pin_configure_dt(&botao,
                              GPIO_INPUT) < 0)
        return -1;

    return 0;
}

/* =====================================================
 * INICIALIZACAO UART
 * ===================================================== */

static int inicializar_uart(void)
{
    if (!device_is_ready(uart)) {
        return -1;
    }

    return 0;
}

/* =====================================================
 * DETECCAO DO BOTAO
 * ===================================================== */

static bool botao_pressionado(void)
{
    int valor = gpio_pin_get_dt(&botao);

    return (valor == 1);
}

/*
 * A funcao utiliza a logica ativa da GPIO.
 * Como o botao e ativo em nivel baixo,
 * gpio_pin_get_dt retorna 1 quando pressionado.
 */

static bool aguardar_botao(void)
{
    if (!botao_pressionado()) {
        return false;
    }

    k_msleep(TEMPO_DEBOUNCE_MS);

    if (!botao_pressionado()) {
        return false;
    }

    /* Aguarda a liberacao do botao */
    while (botao_pressionado()) {
        k_msleep(10);
    }

    return true;
}

/* =====================================================
 * INICIO DO SINCRONISMO
 * ===================================================== */

static void iniciar_sincronismo(void)
{
    instante_inicio = k_uptime_get();

    estado = (DEVICE_ID == PLACA_A)
             ? ESTADO_TRANSMISSOR
             : ESTADO_RECEPTOR;

    atualizar_led();
}

/* =====================================================
 * ATUALIZACAO DOS ESTADOS
 * ===================================================== */

static void atualizar_estado(void)
{
    int64_t tempo_atual = k_uptime_get();

    int64_t tempo_decorrido =
        tempo_atual - instante_inicio;

    uint32_t ciclo =
        (uint32_t)(tempo_decorrido / TEMPO_CICLO_MS);

    /*
     * Ciclo par:
     * A transmite e B recebe.
     *
     * Ciclo impar:
     * B transmite e A recebe.
     */

    bool placa_a_transmite = ((ciclo % 2) == 0);

    bool esta_transmitindo =
        (DEVICE_ID == PLACA_A)
        ? placa_a_transmite
        : !placa_a_transmite;

    enum estado_sistema novo_estado =
        esta_transmitindo
        ? ESTADO_TRANSMISSOR
        : ESTADO_RECEPTOR;

    if (novo_estado != estado) {
        estado = novo_estado;
        atualizar_led();
    }
}

/* =====================================================
 * TRANSMISSAO UART
 * ===================================================== */

static void transmitir_dados(void)
{
    /*
     * Envia identificador da placa e estado.
     * Exemplo: A:TX
     */

    const char *mensagem;

    if (DEVICE_ID == PLACA_A) {
        mensagem = "A:TX\n";
    } else {
        mensagem = "B:TX\n";
    }

    for (int i = 0; mensagem[i] != '\0'; i++) {
        uart_poll_out(uart, mensagem[i]);
    }
}

/* =====================================================
 * RECEPCAO UART
 * ===================================================== */

static void receber_dados(void)
{
    unsigned char caractere;

    /*
     * uart_poll_in retorna 0 quando
     * existe um caractere disponivel.
     */

    while (uart_poll_in(uart, &caractere) == 0) {

        if (caractere == '\n') {
            mensagens_recebidas++;
        }
    }
}

/* =====================================================
 * PROGRAMA PRINCIPAL
 * ===================================================== */

int main(void)
{
    if (inicializar_gpio() != 0) {
        return 0;
    }

    if (inicializar_uart() != 0) {
        return 0;
    }

    /* Estado inicial */
    estado = ESTADO_IDLE;
    atualizar_led();

    /* Aguarda o acionamento do botao */
    while (estado == ESTADO_IDLE) {

        if (aguardar_botao()) {
            iniciar_sincronismo();
            break;
        }

        k_msleep(10);
    }

    int64_t ultima_transmissao = 0;

    /* Operacao continua */
    while (1) {

        atualizar_estado();

        if (estado == ESTADO_TRANSMISSOR) {

            int64_t agora = k_uptime_get();

            if (agora - ultima_transmissao >=
                TEMPO_TRANSMISSAO_MS) {

                transmitir_dados();
                ultima_transmissao = agora;
            }
        }

        else if (estado == ESTADO_RECEPTOR) {

            receber_dados();
        }

        k_msleep(5);
    }

    return 0;
}
