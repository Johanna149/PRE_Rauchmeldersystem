/*
 * SPDX-FileCopyrightText: 2022-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"

#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

#include "wifi.h"

const static char *TAG = "MQ2";
static int adc_raw[10];
static int voltage[10];

/*---------------------------------------------------------------
        Server Konfiguration
---------------------------------------------------------------*/
#define SERVER_URL "http://10.0.0.103:5297/api/sensor-data"
#define DEVICE_ID      "ESP32-001"
#define WIFI_SSID      "UnserDollerProfessor"
#define WIFI_PASSWORD  "mgin_3ahbgm"

/*---------------------------------------------------------------
        ADC General Macros
---------------------------------------------------------------*/
#if CONFIG_IDF_TARGET_ESP32
#define EXAMPLE_ADC1_CHAN0          ADC_CHANNEL_6
#endif

#define EXAMPLE_ADC_ATTEN           ADC_ATTEN_DB_12

/*---------------------------------------------------------------
        MQ-2 Einstellungen
---------------------------------------------------------------*/
#define MQ2_VCC     5.0f     // Versorgungsspannung vom MQ-2 Modul
#define MQ2_RL      5.0f     // Lastwiderstand in kOhm, oft 5k oder 10k
#define MQ2_R0      10.0f    // Platzhalter, später kalibrieren!

/*---------------------------------------------------------------
        HTTP Client Handler
---------------------------------------------------------------*/
static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    switch (evt->event_id) {
    case HTTP_EVENT_ERROR:
        ESP_LOGD(TAG, "HTTP_EVENT_ERROR");
        break;
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_CONNECTED");
        break;
    case HTTP_EVENT_HEADER_SENT:
        ESP_LOGD(TAG, "HTTP_EVENT_HEADER_SENT");
        break;
    case HTTP_EVENT_ON_HEADER:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_HEADER, Key=%s, Value=%s", evt->header_key, evt->header_value);
        break;
    case HTTP_EVENT_ON_DATA:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA, len=%zu", evt->data_len);
        break;
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_DISCONNECTED");
        break;
    default:
        break;
    }
    return ESP_OK;
}

static void send_sensor_data_to_server(int adc_raw, int voltage, float vout, float rs, float ratio)
{
    char json_buffer[256];
    
    // JSON-Daten erstellen
    snprintf(json_buffer, sizeof(json_buffer),
        "{\"adc_raw\":%d,\"voltage\":%d,\"vout\":%.3f,\"rs\":%.3f,\"ratio\":%.3f,\"device_id\":\"%s\"}",
        adc_raw, voltage, vout, rs, ratio, DEVICE_ID);

    esp_http_client_config_t config = {
        .url = SERVER_URL,
        .event_handler = http_event_handler,
        .method = HTTP_METHOD_POST,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "HTTP Client Initialisierung fehlgeschlagen");
        return;
    }

    // Header setzen
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json_buffer, strlen(json_buffer));

    // Anfrage senden
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        int status_code = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "HTTP POST Status = %d", status_code);
    } else {
        ESP_LOGE(TAG, "HTTP POST Fehler: %s", esp_err_to_name(err));
    }

    esp_http_client_cleanup(client);
}

void app_main(void)
{
    // WLAN
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_sta();

    // ADC initialisieren
    adc_oneshot_unit_handle_t adc1_handle = NULL;

    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = ADC_UNIT_1,
    };

    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config, &adc1_handle));

    adc_oneshot_chan_cfg_t config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };

    ESP_ERROR_CHECK(
        adc_oneshot_config_channel(
            adc1_handle,
            ADC_CHANNEL_6,
            &config
        )
    );

    while (1)
    {
        ESP_ERROR_CHECK(
            adc_oneshot_read(
                adc1_handle,
                ADC_CHANNEL_6,
                &adc_raw[0]
            )
        );

        voltage[0] = (adc_raw[0] * 3300) / 4095;

        float vout = voltage[0] / 1000.0f;

        ESP_LOGI(TAG, "ADC Raw: %d", adc_raw[0]);
        ESP_LOGI(TAG, "Voltage: %d mV", voltage[0]);
        ESP_LOGI(TAG, "Vout: %.3f V", vout);

        if (vout > 0.01f)
        {
            float rs = MQ2_RL * (MQ2_VCC - vout) / vout;
            float ratio = rs / MQ2_R0;

            ESP_LOGI(TAG, "Rs: %.3f kOhm", rs);
            ESP_LOGI(TAG, "Ratio: %.3f", ratio);

            send_sensor_data_to_server(
                adc_raw[0],
                voltage[0],
                vout,
                rs,
                ratio
            );
        }

        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
/*---------------------------------------------------------------
        ADC Calibration
---------------------------------------------------------------*/
static bool example_adc_calibration_init(adc_unit_t unit, adc_channel_t channel, adc_atten_t atten, adc_cali_handle_t *out_handle)
{
    adc_cali_handle_t handle = NULL;
    esp_err_t ret = ESP_FAIL;
    bool calibrated = false;

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    if (!calibrated) {
        ESP_LOGI(TAG, "calibration scheme version is %s", "Curve Fitting");
        adc_cali_curve_fitting_config_t cali_config = {
            .unit_id = unit,
            .chan = channel,
            .atten = atten,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        ret = adc_cali_create_scheme_curve_fitting(&cali_config, &handle);
        if (ret == ESP_OK) {
            calibrated = true;
        }
    }
#endif

#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    if (!calibrated) {
        ESP_LOGI(TAG, "calibration scheme version is %s", "Line Fitting");
        adc_cali_line_fitting_config_t cali_config = {
            .unit_id = unit,
            .atten = atten,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        ret = adc_cali_create_scheme_line_fitting(&cali_config, &handle);
        if (ret == ESP_OK) {
            calibrated = true;
        }
    }
#endif

    *out_handle = handle;

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Calibration Success");
    } else if (ret == ESP_ERR_NOT_SUPPORTED || !calibrated) {
        ESP_LOGW(TAG, "eFuse not burnt, skip software calibration");
    } else {
        ESP_LOGE(TAG, "Invalid arg or no memory");
    }

    return calibrated;
}

static void example_adc_calibration_deinit(adc_cali_handle_t handle)
{
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    ESP_LOGI(TAG, "deregister %s calibration scheme", "Curve Fitting");
    ESP_ERROR_CHECK(adc_cali_delete_scheme_curve_fitting(handle));

#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    ESP_LOGI(TAG, "deregister %s calibration scheme", "Line Fitting");
    ESP_ERROR_CHECK(adc_cali_delete_scheme_line_fitting(handle));
#endif
}