#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "rom/ets_sys.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_event_loop.h"
#include "nvs_flash.h"
#include "tcpip_adapter.h"
#include "mqtt_client.h"

// --- 1. CONFIGURACIÓN DE RED Y MQTT ---
#define WIFI_SSID   "RaspAguadas"
#define WIFI_PASS   "12345678"

#define MQTT_BROKER "mqtt://10.10.10.1:1883"
#define MQTT_USER   "aguadasTeam" 
#define MQTT_PASS   "aguada2026"  

// --- 2. TÓPICOS MQTT ---
// Tanque 1 (Sensor 1)
#define TOPIC_T1_NIVEL  "granja/tanque/T1/nivel"
#define TOPIC_T1_BOMBA  "granja/tanque/T1/bomba/estado"
#define TOPIC_T1_STATUS "granja/tanque/T1/status"

// Aguada 1 (Sensor 2)
#define TOPIC_A1_NIVEL  "granja/aguada/A1/nivel"
#define TOPIC_A1_STATUS "granja/aguada/A1/status"

// --- 3. HARDWARE Y LÍMITES ---
#define TRIGGER_PIN_1 GPIO_NUM_15 // D8 (Tanque)
#define ECHO_PIN_1    GPIO_NUM_13 // D7 (Tanque)
#define TRIGGER_PIN_2 GPIO_NUM_14 // D5 (Aguada)
#define ECHO_PIN_2    GPIO_NUM_4  // D2 (Aguada)
#define RELE_PIN      GPIO_NUM_12 // D6 (Bomba Tanque)

// Límites Tanque 1 (Ajustar a la realidad)
#define T1_DIST_VACIO  2  
#define T1_DIST_LLENO  40

// Límites Aguada 1 (Ajustar a la realidad)
#define A1_DIST_VACIO  2
#define A1_DIST_LLENO  40 

static const char *TAG = "RASP_AGUADAS";
static esp_mqtt_client_handle_t mqtt_client = NULL;

static EventGroupHandle_t wifi_event_group;
const int WIFI_CONNECTED_BIT = BIT0;

// --- FUNCIONES AUXILIARES ---

uint32_t measure_distance(gpio_num_t trigger_pin, gpio_num_t echo_pin) {
    gpio_set_level(trigger_pin, 0);
    ets_delay_us(2);
    gpio_set_level(trigger_pin, 1);
    ets_delay_us(10);
    gpio_set_level(trigger_pin, 0);

    uint32_t start_time = esp_timer_get_time();
    while(gpio_get_level(echo_pin) == 0) {
        if(esp_timer_get_time() - start_time > 20000) return 9999;
    }

    uint32_t echo_start = esp_timer_get_time();
    while(gpio_get_level(echo_pin) == 1) {
        if(esp_timer_get_time() - echo_start > 25000) return 9999;
    }
    uint32_t echo_end = esp_timer_get_time();

    return (echo_end - echo_start) / 58;
}

uint32_t calcular_porcentaje(uint32_t distancia, uint32_t dist_vacio, uint32_t dist_lleno) {
    if (dist_vacio < dist_lleno) {
        if (distancia <= dist_vacio) return 0;
        if (distancia >= dist_lleno) return 100;
        uint32_t rango = dist_lleno - dist_vacio;
        uint32_t valor_actual = distancia - dist_vacio;
        return (valor_actual * 100) / rango;
    } else {
        if (distancia <= dist_lleno) return 100;
        if (distancia >= dist_vacio) return 0;
        uint32_t rango = dist_vacio - dist_lleno;
        uint32_t valor_actual = distancia - dist_lleno;
        return 100 - ((valor_actual * 100) / rango);
    }
}

// --- CONEXIONES (WI-FI y MQTT) ---

static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT) {
        if (event_id == WIFI_EVENT_STA_START) {
            ESP_LOGI(TAG, "Wi-Fi iniciado, conectando...");
            esp_wifi_connect();
        } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            ESP_LOGI(TAG, "Desconectado del AP, reintentando...");
            esp_wifi_connect();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "Obtenida IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_manual(void) {
    wifi_event_group = xEventGroupCreate();
    
    tcpip_adapter_init();
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASS,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(ESP_IF_WIFI_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "Conectando al AP Wi-Fi manual...");
}

static esp_err_t mqtt_event_handler_cb(esp_mqtt_event_handle_t event) {
    if (event->event_id == MQTT_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "¡Conectado al Broker MQTT en %s!", MQTT_BROKER);
        // Enviamos un status inicial al conectar
        esp_mqtt_client_publish(mqtt_client, TOPIC_T1_STATUS, "online", 0, 1, 0);
        esp_mqtt_client_publish(mqtt_client, TOPIC_A1_STATUS, "online", 0, 1, 0);
    }
    return ESP_OK;
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data) {
    mqtt_event_handler_cb(event_data);
}

// --- BUCLE PRINCIPAL ---

void app_main() {
    // 1. Iniciar NVS (Memoria requerida por el Wi-Fi)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // 2. Conectar Wi-Fi usando nuestros #define
    wifi_init_manual();

    // 3. Esperar a que el WiFi obtenga IP antes de iniciar MQTT
    ESP_LOGI(TAG, "Esperando conexión Wi-Fi...");
    xEventGroupWaitBits(wifi_event_group, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
    ESP_LOGI(TAG, "Wi-Fi conectado, iniciando MQTT...");

    // 4. Configurar e Iniciar MQTT
    esp_mqtt_client_config_t mqtt_cfg = {
        .uri = MQTT_BROKER,
        .username = MQTT_USER,
        .password = MQTT_PASS
    };
    mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(mqtt_client, ESP_EVENT_ANY_ID, mqtt_event_handler, mqtt_client);
    esp_mqtt_client_start(mqtt_client);

    // 5. Configurar Hardware
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << TRIGGER_PIN_1) | (1ULL << TRIGGER_PIN_2) | (1ULL << RELE_PIN),
        .pull_down_en = 0,
        .pull_up_en = 0
    };
    gpio_config(&io_conf);

    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pin_bit_mask = (1ULL << ECHO_PIN_1) | (1ULL << ECHO_PIN_2);
    gpio_config(&io_conf);

    gpio_set_level(TRIGGER_PIN_1, 0);
    gpio_set_level(TRIGGER_PIN_2, 0);
    gpio_set_level(RELE_PIN, 0); 

    bool bomba_activa = false;

    while(1) {
        uint32_t dist1 = measure_distance(TRIGGER_PIN_1, ECHO_PIN_1);
        vTaskDelay(pdMS_TO_TICKS(50)); 
        uint32_t dist2 = measure_distance(TRIGGER_PIN_2, ECHO_PIN_2);

        if (dist1 != 9999 && mqtt_client != NULL) {
            uint32_t porc1 = calcular_porcentaje(dist1, T1_DIST_VACIO, T1_DIST_LLENO);

            ESP_LOGI(TAG, "T1: dist=%u cm, nivel=%u%%", dist1, porc1);

            // Control de Bomba (Tanque 1)
            if (porc1 <= 20 && !bomba_activa) {
                bomba_activa = true;
                gpio_set_level(RELE_PIN, 1); 
            } 
            else if (porc1 >= 80 && bomba_activa) {
                bomba_activa = false;
                gpio_set_level(RELE_PIN, 0); 
            }

            char json_buf[64];
            snprintf(json_buf, sizeof(json_buf), "{\"distancia_cm\":%u,\"nivel_pct\":%u}", dist1, porc1);
            ESP_LOGI(TAG, "Publicando T1: %s", json_buf);
            esp_mqtt_client_publish(mqtt_client, TOPIC_T1_NIVEL, json_buf, 0, 1, 0);

            // Publicar Estado de Bomba (String puro)
            const char* estado_bomba = bomba_activa ? "on" : "off";
            esp_mqtt_client_publish(mqtt_client, TOPIC_T1_BOMBA, estado_bomba, 0, 1, 0);
            
            // Status de rutina
            esp_mqtt_client_publish(mqtt_client, TOPIC_T1_STATUS, "ok", 0, 1, 0);
        } else {
            ESP_LOGW(TAG, "T1: medición fallida (dist=9999)");
        }

        if (dist2 != 9999 && mqtt_client != NULL) {
            uint32_t porc2 = calcular_porcentaje(dist2, A1_DIST_VACIO, A1_DIST_LLENO);

            ESP_LOGI(TAG, "A1: dist=%u cm, nivel=%u%%", dist2, porc2);

            char json_buf[64];
            snprintf(json_buf, sizeof(json_buf), "{\"distancia_cm\":%u,\"nivel_pct\":%u}", dist2, porc2);
            ESP_LOGI(TAG, "Publicando A1: %s", json_buf);
            esp_mqtt_client_publish(mqtt_client, TOPIC_A1_NIVEL, json_buf, 0, 1, 0);

            // Status de rutina
            esp_mqtt_client_publish(mqtt_client, TOPIC_A1_STATUS, "ok", 0, 1, 0);
        } else {
            ESP_LOGW(TAG, "A1: medición fallida (dist=9999)");
        }

        // Lectura de datos cada 2 segundos
        ESP_LOGI(TAG, "Heap libre: %u bytes", esp_get_free_heap_size());
        vTaskDelay(pdMS_TO_TICKS(2000)); 
    }
}