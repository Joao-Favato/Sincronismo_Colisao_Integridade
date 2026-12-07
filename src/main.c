#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/hwinfo.h>

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

LOG_MODULE_REGISTER(uart_sync, LOG_LEVEL_INF);

/* =====================================================
 * CONFIGURACOES
 * ===================================================== */

#define TEMPO_CICLO_MS              5000
#define TEMPO_DEBOUNCE_MS             30
#define TEMPO_TRANSMISSAO_MS         200
#define TEMPO_TIMEOUT_RX_MS         1000
#define TEMPO_TOLERANCIA_COLISAO_MS  450
#define TEMPO_TIMEOUT_PKT_MS          50  /* Timeout curto para detectar pacote truncado */

/* Protocolo de pacote: [START][TIPO][LEN][PAYLOAD...][CRC8] */
#define PKT_START         0xAAU
#define MAX_PAYLOAD_LEN   32U
#define PKT_OVERHEAD      4U              /* START + TIPO + LEN + CRC8 */
#define PKT_MAX_SIZE      (PKT_OVERHEAD + MAX_PAYLOAD_LEN)
#define RX_BUF_SIZE       256U

#define CRC8_POLY         0x07U
#define CRC8_INIT         0x00U

#define MSG_TX            'T'
#define MSG_COLISAO       'C'

enum {
    IDX_START = 0,
    IDX_TIPO,
    IDX_LEN,
    IDX_PAYLOAD
};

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
 * UART0 (PTA1 = RX, PTA2 = TX) + RING BUFFER
 * ===================================================== */

static const struct device *uart =
    DEVICE_DT_GET(DT_NODELABEL(uart0));

RING_BUF_DECLARE(rx_ringbuf, RX_BUF_SIZE);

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
static int64_t inicio_conflito_tx = 0;

/* Buffer de remontagem do pacote recebido */
static uint8_t rx_pkt_buf[PKT_MAX_SIZE];
static size_t rx_pkt_pos = 0U;
static size_t rx_pkt_esperado = 0U;
static int64_t rx_pkt_inicio_ms = 0;

/* ID da placa que sera TX (12 bytes) */
static const uint8_t ID_PLACA_TX[12] = {
    0x00, 0x00, 0x00, 0x47, 0x00, 0x0B,
    0x90, 0x03, 0x28, 0x68, 0x4E, 0x45
};

static bool sou_placa_tx(void)
{
    uint8_t meu_id[16] = {0};
    size_t len = hwinfo_get_device_id(meu_id, sizeof(meu_id));

    if (len != (size_t)sizeof(ID_PLACA_TX)) {
        return false;
    }

    return memcmp(meu_id, ID_PLACA_TX, sizeof(ID_PLACA_TX)) == 0;
}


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
 * INICIALIZACAO DOS PERIFERICOS E ISR DA UART
 * ===================================================== */

static void uart_isr_callback(const struct device *dev, void *user_data)
{
    ARG_UNUSED(user_data);
    uint8_t chunk[32];

    if (!uart_irq_update(dev)) {
        return;
    }

    while (uart_irq_rx_ready(dev)) {
        int len = uart_fifo_read(dev, chunk, sizeof(chunk));
        if (len > 0) {
            (void)ring_buf_put(&rx_ringbuf, chunk, (size_t)len);
        }
    }
}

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

    uart_irq_callback_user_data_set(uart, uart_isr_callback, NULL);
    uart_irq_rx_enable(uart);

    return 0;
}

/* Descarta bytes residuais no ring buffer e reseta a remontagem do pacote */
static void limpar_buffer_uart(void)
{
    uint8_t lixo;
    while (ring_buf_get(&rx_ringbuf, &lixo, 1U) == 1U) {
        /* esvazia ring buffer */
    }

    rx_pkt_pos = 0U;
    rx_pkt_esperado = 0U;
    inicio_conflito_tx = 0;
}

/* =====================================================
 * ENVIO E REMONTAGEM DE PACOTES COM INTEGRIDADE
 * ===================================================== */

/* Monta e envia pacote no formato: [START][TIPO][LEN][PAYLOAD...][CRC8] */
static void enviar_pacote(uint8_t tipo, const char *mensagem)
{
    static uint32_t pkt_no_ciclo = 0U;
    static int64_t ultimo_tx_ms = 0;

    size_t len = (mensagem != NULL) ? strlen(mensagem) : 0U;
    if (len > MAX_PAYLOAD_LEN) {
        len = MAX_PAYLOAD_LEN;
    }

    uint8_t pkt[PKT_MAX_SIZE];
    pkt[IDX_START] = PKT_START;
    pkt[IDX_TIPO]  = tipo;
    pkt[IDX_LEN]   = (uint8_t)len;

    if (len > 0U) {
        memcpy(&pkt[IDX_PAYLOAD], mensagem, len);
    }

    size_t pos_crc = IDX_PAYLOAD + len;
    pkt[pos_crc] = crc8(pkt, pos_crc, CRC8_POLY, CRC8_INIT, false);

    size_t total_envio = pos_crc + 1U;

    /* Injeta 4 falhas previsiveis a cada ciclo de 5s (nos pacotes 5, 10, 15 e 20) */
    if (tipo == MSG_TX && len > 0U) {
        int64_t agora = k_uptime_get();

        /* Se ficou mais de 1s sem transmitir, comecou um novo ciclo de 5s */
        if ((agora - ultimo_tx_ms) > 1000) {
            pkt_no_ciclo = 0U;
        }
        ultimo_tx_ms = agora;
        pkt_no_ciclo++;

        if (pkt_no_ciclo == 5U || pkt_no_ciclo == 15U) {
            /* Erro 1: inverte 1 bit do payload apos calcular o CRC8 */
            pkt[IDX_PAYLOAD] ^= 0x01U;
            LOG_WRN("[TX Ciclo] Pacote %u: bit corrompido (CRC8)", pkt_no_ciclo);
        } else if (pkt_no_ciclo == 10U || pkt_no_ciclo == 20U) {
            /* Erro 2: envia 2 bytes a menos que o informado em LEN */
            total_envio -= 2U;
            LOG_WRN("[TX Ciclo] Pacote %u: truncado (%zu/%zu bytes)",
                    pkt_no_ciclo, total_envio, pos_crc + 1U);
        }
    }

    for (size_t i = 0; i < total_envio; i++) {
        uart_poll_out(uart, pkt[i]);
    }
}

enum rx_status {
    RX_AGUARDANDO,
    RX_PACOTE_OK,
    RX_ERRO_INTEGRIDADE
};

static enum rx_status ler_pacote_uart(uint8_t *pkt_out, size_t *tam_out, int64_t agora)
{
    uint8_t byte;

    while (ring_buf_get(&rx_ringbuf, &byte, 1U) == 1U) {
        if (rx_pkt_pos == IDX_START) {
            if (byte != PKT_START) {
                continue;
            }
            rx_pkt_inicio_ms = agora;
            rx_pkt_buf[rx_pkt_pos++] = byte;
        } else if (rx_pkt_pos == IDX_TIPO) {
            rx_pkt_buf[rx_pkt_pos++] = byte;
        } else if (rx_pkt_pos == IDX_LEN) {
            if (byte > MAX_PAYLOAD_LEN) {
                LOG_WRN("Tamanho de payload invalido: %u (max %u)", byte, MAX_PAYLOAD_LEN);
                rx_pkt_pos = 0U;
                rx_pkt_esperado = 0U;
                return RX_ERRO_INTEGRIDADE;
            }
            rx_pkt_buf[rx_pkt_pos++] = byte;
            rx_pkt_esperado = PKT_OVERHEAD + byte;
        } else {
            rx_pkt_buf[rx_pkt_pos++] = byte;

            if (rx_pkt_pos == rx_pkt_esperado) {
                memcpy(pkt_out, rx_pkt_buf, rx_pkt_esperado);
                *tam_out = rx_pkt_esperado;
                rx_pkt_pos = 0U;
                rx_pkt_esperado = 0U;
                return RX_PACOTE_OK;
            }
        }
    }

    /* Detecta pacote truncado (nao chegaram todos os caracteres prometidos em LEN) */
    if (rx_pkt_pos > 0U && (agora - rx_pkt_inicio_ms) > TEMPO_TIMEOUT_PKT_MS) {
        LOG_WRN("Timeout RX: pacote truncado (%zu/%zu bytes) descartado",
                rx_pkt_pos, rx_pkt_esperado);
        rx_pkt_pos = 0U;
        rx_pkt_esperado = 0U;
        return RX_ERRO_INTEGRIDADE;
    }

    return RX_AGUARDANDO;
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

    /* Avisa imediatamente a outra placa usando o novo formato de pacote */
    enviar_pacote(MSG_COLISAO, "COLISAO");
}

static void iniciar_sincronismo(void)
{
    limpar_buffer_uart();

    instante_inicio = k_uptime_get();
    ultimo_rx_valido = instante_inicio;

    /* Mesmo codigo nas duas placas: o ID define o papel inicial */
    papel_inicial_tx = sou_placa_tx();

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
    uint8_t pkt[PKT_MAX_SIZE];
    size_t tam = 0U;
    enum rx_status status;

    /* 1. Verifica se a outra placa tambem esta transmitindo (Colisao TX-TX) */
    while ((status = ler_pacote_uart(pkt, &tam, agora)) != RX_AGUARDANDO) {
        if (status != RX_PACOTE_OK) {
            continue;
        }

        uint8_t crc_calc = crc8(pkt, tam - 1U, CRC8_POLY, CRC8_INIT, false);
        if (pkt[tam - 1U] != crc_calc) {
            LOG_WRN("TX ignorou pacote corrompido (CRC invalido)");
            continue;
        }

        if (pkt[IDX_TIPO] == MSG_COLISAO) {
            entrar_em_colisao();
            return;
        }

        if (pkt[IDX_TIPO] == MSG_TX) {
            if (inicio_conflito_tx == 0) {
                inicio_conflito_tx = agora;
            } else if ((agora - inicio_conflito_tx) >= TEMPO_TOLERANCIA_COLISAO_MS) {
                entrar_em_colisao();
                return;
            }
        }
    }

    if (inicio_conflito_tx != 0 &&
        (agora - inicio_conflito_tx) > (TEMPO_TOLERANCIA_COLISAO_MS + TEMPO_TRANSMISSAO_MS)) {
        inicio_conflito_tx = 0;
    }

    /* 2. Envia pacote de transmissao periodicamente */
    if ((agora - *ultima_transmissao) >= TEMPO_TRANSMISSAO_MS) {
        enviar_pacote(MSG_TX, "SYNC_OK");
        *ultima_transmissao = agora;
    }
}

static void processar_receptor(void)
{
    int64_t agora = k_uptime_get();
    uint8_t pkt[PKT_MAX_SIZE];
    size_t tam = 0U;
    enum rx_status status;

    /* 1. Le pacotes e aplica feedback visual de integridade */
    while ((status = ler_pacote_uart(pkt, &tam, agora)) != RX_AGUARDANDO) {
        if (status == RX_ERRO_INTEGRIDADE) {
            /* Magenta: erro de tamanho ou pacote truncado */
            led_set(1, 0, 1);
            continue;
        }

        uint8_t crc_rx = pkt[tam - 1U];
        uint8_t crc_calc = crc8(pkt, tam - 1U, CRC8_POLY, CRC8_INIT, false);

        if (crc_rx != crc_calc) {
            /* Magenta: erro de integridade de conteudo (CRC8) */
            led_set(1, 0, 1);
            LOG_WRN("Checksum CRC8 invalido! Recebido: 0x%02X | Esperado: 0x%02X",
                    crc_rx, crc_calc);
            continue;
        }

        if (pkt[IDX_TIPO] == MSG_COLISAO) {
            entrar_em_colisao();
            return;
        }

        if (pkt[IDX_TIPO] == MSG_TX) {
            uint8_t len = pkt[IDX_LEN];
            char texto[MAX_PAYLOAD_LEN + 1U];
            memcpy(texto, &pkt[IDX_PAYLOAD], len);
            texto[len] = '\0';

            /* Ciano: pacote integro (tamanho e CRC8 validos) */
            led_set(0, 1, 1);
            LOG_INF("Pacote integro (%u bytes): \"%s\"", len, texto);
            ultimo_rx_valido = agora;
        }
    }

    /* 2. Se nao recebeu pacote integro dentro do timeout, ambas estao em RX (Colisao RX-RX) */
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
                enviar_pacote(MSG_COLISAO, "COLISAO");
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