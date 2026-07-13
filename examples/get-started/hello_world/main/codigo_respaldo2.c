#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "rom/ets_sys.h"

// Pines Sensores
#define TRIGGER_PIN_1 GPIO_NUM_15 // D8
#define ECHO_PIN_1    GPIO_NUM_13 // D7
#define TRIGGER_PIN_2 GPIO_NUM_14 // D5
#define ECHO_PIN_2    GPIO_NUM_4  // D2

// Pin del Relé
#define RELE_PIN      GPIO_NUM_2  // D4

// CONFIGURACIÓN DEL TANQUE (Ajustá estos cm según tu tanque real)
// RECUERDA: Distancia Máxima = Tanque Vacío | Distancia Mínima = Tanque Lleno
#define DISTANCIA_VACIO  100 // cm cuando el agua está abajo de todo (0%)
#define DISTANCIA_LLENO  10  // cm cuando el agua está arriba de todo (100%)

static const char *TAG = "TANQUE";

// Función para medir distancia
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

// Función para calcular porcentaje INVERTIDO (para Tanque de Agua)
uint32_t calcular_porcentaje_tanque(uint32_t distancia) {
    // Si la distancia es menor que la de lleno, está al 100%
    if (distancia <= DISTANCIA_LLENO) return 100;
    // Si la distancia es mayor que la de vacío, está al 0%
    if (distancia >= DISTANCIA_VACIO) return 0;

    uint32_t rango = DISTANCIA_VACIO - DISTANCIA_LLENO;
    uint32_t valor_actual = distancia - DISTANCIA_LLENO;
    
    // Invertimos la regla de 3: a menor distancia, mayor porcentaje
    return 100 - ((valor_actual * 100) / rango);
}

void app_main() {
    // Configuración de Salidas (Triggers y Relé)
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << TRIGGER_PIN_1) | (1ULL << TRIGGER_PIN_2) | (1ULL << RELE_PIN),
        .pull_down_en = 0,
        .pull_up_en = 0
    };
    gpio_config(&io_conf);

    // Configuración de Entradas (Echos)
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pin_bit_mask = (1ULL << ECHO_PIN_1) | (1ULL << ECHO_PIN_2);
    gpio_config(&io_conf);

    // Inicializar pines
    gpio_set_level(TRIGGER_PIN_1, 0);
    gpio_set_level(TRIGGER_PIN_2, 0);
    gpio_set_level(RELE_PIN, 0); // Arranca apagado (o prendido si es Low Level)

    bool bomba_activa = false;

    while(1) {
        // 1. Leer Sensores
        uint32_t dist1 = measure_distance(TRIGGER_PIN_1, ECHO_PIN_1);
        vTaskDelay(pdMS_TO_TICKS(50)); 
        uint32_t dist2 = measure_distance(TRIGGER_PIN_2, ECHO_PIN_2);

        if (dist1 != 9999 && dist2 != 9999) {
            // 2. Calcular porcentajes de tanque
            uint32_t porc1 = calcular_porcentaje_tanque(dist1);
            uint32_t porc2 = calcular_porcentaje_tanque(dist2); // El sensor 2 solo mide

            // 3. Lógica de control para el Sensor 1
            if (porc1 <= 20 && !bomba_activa) {
                bomba_activa = true;
                gpio_set_level(RELE_PIN, 1); // ENCENDER RELÉ (Cambiar a 0 si tu relé es inverso)
                ESP_LOGW(TAG, "¡ALERTA! Nivel bajo (%u%%). Bomba ENCENDIDA.", porc1);
            } 
            else if (porc1 >= 80 && bomba_activa) {
                bomba_activa = false;
                gpio_set_level(RELE_PIN, 0); // APAGAR RELÉ (Cambiar a 1 si tu relé es inverso)
                ESP_LOGW(TAG, "¡LLENO! Nivel suficiente (%u%%). Bomba APAGADA.", porc1);
            }

            // 4. Mostrar estado actual en consola
            const char* estado_bomba = bomba_activa ? "ENCENDIDA" : "APAGADA";
            ESP_LOGI(TAG, "Tanque 1: %u%% (%u cm) | Sensor 2: %u%% | Bomba: %s", 
                     porc1, dist1, porc2, estado_bomba);

        } else {
            ESP_LOGE(TAG, "Error: Error de lectura en los sensores.");
        }

        // Lectura cada 1.5 segundos
        vTaskDelay(pdMS_TO_TICKS(1500)); 
    }
}