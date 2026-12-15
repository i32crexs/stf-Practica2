/******************************************************************************
* FILENAME : wifi.c
*
* DESCRIPTION : TASK_WIFI. Tarea Wi-Fi en modo punto de acceso
*               ("STF-P2-LogFlash") ampliada con:
*                 - modo estacion (WIFI_USE_STA=1) con reconexion automatica,
*                 - indicador de enlace wifi_up() que consulta TASK_COMMS para
*                   saber si hay red (estaciones asociadas en AP / IP en STA).
*               Cuando el router se apaga o el PC abandona el AP, el indicador
*               baja al instante y el ESP32 pasa a OFFLINE sin esperar timeouts.
******************************************************************************/
// libc
#include <stdio.h>
#include <string.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// esp
#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_timer.h>

// propias
#include "config.h"
#include "wifi.h"

static const char *TAG = "STF_P2:TASK_WIFI";

static volatile bool    s_sta_ip = false;       // STA: asociado y con IP
static volatile uint8_t s_ap_stations = 0;      // AP: estaciones asociadas
static esp_timer_handle_t s_retry_timer;

bool wifi_up(void)
{
#if WIFI_USE_STA
    return s_sta_ip;
#else
    return s_ap_stations > 0;
#endif
}

uint8_t wifi_stations(void) { return s_ap_stations; }

int wifi_rssi(void)
{
#if WIFI_USE_STA
    wifi_ap_record_t ap;
    if (!s_sta_ip || esp_wifi_sta_get_ap_info(&ap) != ESP_OK)
        return 0;
    return ap.rssi;
#else
    return 0;
#endif
}

// Configuracion del punto de acceso
#if !WIFI_USE_STA
static wifi_config_t ap_config = {
    .ap = {
        .ssid = WIFI_AP_SSID,
        .password = WIFI_AP_PASS,
        .ssid_len = 0,
        .channel = WIFI_AP_CHANNEL,
        .authmode = WIFI_AUTH_WPA2_PSK,
        .max_connection = 2,
        .beacon_interval = 100
    },
};
#endif

static void retry_cb(void *arg)
{
    (void)arg;
    esp_wifi_connect();
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT)
    {
        switch (id)
        {
            case WIFI_EVENT_STA_START:
                esp_wifi_connect();
                break;
            case WIFI_EVENT_STA_DISCONNECTED:
                if (s_sta_ip)
                    ESP_LOGW(TAG, "Wi-Fi perdido. Reintentando cada 1 s...");
                s_sta_ip = false;
                esp_timer_start_once(s_retry_timer, 1000 * 1000);
                break;
            case WIFI_EVENT_AP_STACONNECTED:
                s_ap_stations++;
                ESP_LOGI(TAG, "Estacion conectada al AP (total %u)", s_ap_stations);
                break;
            case WIFI_EVENT_AP_STADISCONNECTED:
                if (s_ap_stations) s_ap_stations--;
                ESP_LOGW(TAG, "Estacion desconectada del AP (quedan %u)", s_ap_stations);
                break;
            default:
                break;
        }
    }
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Conectado al router. IP: " IPSTR, IP2STR(&e->ip_info.ip));
        s_sta_ip = true;
    }
}

SYSTEM_TASK(TASK_WIFI)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task wifi running (modo %s)", WIFI_USE_STA ? "ESTACION" : "PUNTO DE ACCESO");

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    const esp_timer_create_args_t targs = { .callback = retry_cb, .name = "wifi_retry" };
    ESP_ERROR_CHECK(esp_timer_create(&targs, &s_retry_timer));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();

#if WIFI_USE_STA
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL));

    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    strncpy((char *)wc.sta.ssid, WIFI_SSID, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, WIFI_PASS, sizeof(wc.sta.password) - 1);
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "Conectando a '%s'...", WIFI_SSID);
#else
    esp_netif_create_default_wifi_ap();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "AP '%s' activo. Une el PC a esta red; el receptor debe quedar en %s:%d",
             WIFI_AP_SSID, SERVER_IP, SERVER_PORT);
#endif
    esp_wifi_set_ps(WIFI_PS_NONE);          // latencia baja: ACK en milisegundos

    TASK_LOOP()
    {
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    ESP_LOGI(TAG, "Deteniendo la tarea Wifi...");
    esp_wifi_stop();
    TASK_END();
}
