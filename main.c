#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/pulse_cnt.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"

static const char *TAG = "ROBOT_PARALLEL";

// --- CHÂN PWM ĐIỀU KHIỂN 2 BTS7960 ---
#define RPWM_L_PIN 4
#define LPWM_L_PIN 5
#define RPWM_R_PIN 6
#define LPWM_R_PIN 7

#define PWM_FREQ_HZ 5000
#define TEST_SPEED  400   // Tốc độ test (Thang 0 - 1023)

// --- CHÂN ENCODER ---
#define ENC_FL_A 15
#define ENC_FL_B 16
#define ENC_RL_A 17
#define ENC_RL_B 18
#define ENC_FR_A 8
#define ENC_FR_B 9
#define ENC_RR_A 10
#define ENC_RR_B 11

pcnt_unit_handle_t pcnt_FL, pcnt_RL, pcnt_FR, pcnt_RR;

// ==========================================
// HÀM KHỞI TẠO VÀ ĐIỀU KHIỂN PWM
// ==========================================
void motor_pwm_init() {
    ledc_timer_config_t timer_cfg = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = PWM_FREQ_HZ, .clk_cfg = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer_cfg);

    int pins[4] = {RPWM_L_PIN, LPWM_L_PIN, RPWM_R_PIN, LPWM_R_PIN};
    for(int i=0; i<4; i++){
        ledc_channel_config_t chan_cfg = {
            .speed_mode = LEDC_LOW_SPEED_MODE, .channel = i,
            .timer_sel = LEDC_TIMER_0, .intr_type = LEDC_INTR_DISABLE,
            .gpio_num = pins[i], .duty = 0, .hpoint = 0
        };
        ledc_channel_config(&chan_cfg);
    }
}

void set_motor_speed(int L_Fwd, int L_Bwd, int R_Fwd, int R_Bwd) {
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, L_Fwd);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, L_Bwd);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, R_Fwd);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_3, R_Bwd);
    for(int i=0; i<4; i++) ledc_update_duty(LEDC_LOW_SPEED_MODE, i);
}

// ==========================================
// HÀM KHỞI TẠO ENCODER (PCNT)
// ==========================================
pcnt_unit_handle_t setup_encoder(int pin_a, int pin_b) {
    pcnt_unit_handle_t unit;
    pcnt_unit_config_t unit_config = { .high_limit = 30000, .low_limit = -30000 };
    pcnt_new_unit(&unit_config, &unit);

    pcnt_glitch_filter_config_t filter_config = { .max_glitch_ns = 1000 };
    pcnt_unit_set_glitch_filter(unit, &filter_config);

    pcnt_channel_handle_t chan_a, chan_b;
    pcnt_chan_config_t chan_a_cfg = { .edge_gpio_num = pin_a, .level_gpio_num = pin_b };
    pcnt_chan_config_t chan_b_cfg = { .edge_gpio_num = pin_b, .level_gpio_num = pin_a };
    pcnt_new_channel(unit, &chan_a_cfg, &chan_a);
    pcnt_new_channel(unit, &chan_b_cfg, &chan_b);

    pcnt_channel_set_edge_action(chan_a, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE);
    pcnt_channel_set_level_action(chan_a, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    pcnt_channel_set_edge_action(chan_b, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(chan_b, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);

    pcnt_unit_enable(unit);
    pcnt_unit_clear_count(unit);
    pcnt_unit_start(unit);
    return unit;
}

// ==========================================
// CÁC HÀM ĐIỀU HƯỚNG XE (SKID STEERING)
// ==========================================
void robot_forward()   { set_motor_speed(TEST_SPEED, 0, TEST_SPEED, 0); ESP_LOGI(TAG, "[TIEN]"); }
void robot_backward()  { set_motor_speed(0, TEST_SPEED, 0, TEST_SPEED); ESP_LOGI(TAG, "[LUI]"); }
void robot_turn_left() { set_motor_speed(0, TEST_SPEED, TEST_SPEED, 0); ESP_LOGI(TAG, "[XOAY TRAI]"); }
void robot_turn_right(){ set_motor_speed(TEST_SPEED, 0, 0, TEST_SPEED); ESP_LOGI(TAG, "[XOAY PHAI]"); }
void robot_stop()      { set_motor_speed(0, 0, 0, 0); ESP_LOGI(TAG, "[DUNG]"); }

void app_main(void)
{
    // Mở khóa bộ đệm USB JTAG
    usb_serial_jtag_driver_config_t usb_cfg = { .rx_buffer_size = 256, .tx_buffer_size = 256 };
    usb_serial_jtag_driver_install(&usb_cfg);

    motor_pwm_init();
    robot_stop();

    pcnt_FL = setup_encoder(ENC_FL_A, ENC_FL_B);
    pcnt_RL = setup_encoder(ENC_RL_A, ENC_RL_B);
    pcnt_FR = setup_encoder(ENC_FR_A, ENC_FR_B);
    pcnt_RR = setup_encoder(ENC_RR_A, ENC_RR_B);

    ESP_LOGI(TAG, "--- HE THONG PARALLEL 4WD SAN SANG ---");
    ESP_LOGI(TAG, "Dieu khien: W(Tien), S(Lui), A(Trai), D(Phai), X(Dung)");

    int vFL = 0, vRL = 0, vFR = 0, vRR = 0;
    
    while (1) {
        // Đọc giá trị 4 Encoder
        pcnt_unit_get_count(pcnt_FL, &vFL);
        pcnt_unit_get_count(pcnt_RL, &vRL);
        pcnt_unit_get_count(pcnt_FR, &vFR);
        pcnt_unit_get_count(pcnt_RR, &vRR);

        // Hiển thị dạng bảng để dễ đối chiếu độ lệch giữa 2 bánh cùng 1 bên
        ESP_LOGI(TAG, "TRAI [Truoc:%6d | Sau:%6d] --- PHAI [Truoc:%6d | Sau:%6d]", vFL, vRL, vFR, vRR);

        // Đọc phím điều khiển Non-blocking
        uint8_t rx_buf[1];
        int rx_bytes = usb_serial_jtag_read_bytes(rx_buf, 1, 0); 
        
        if (rx_bytes > 0) {
            char c = rx_buf[0];
            if      (c == 'w' || c == 'W') robot_forward();
            else if (c == 's' || c == 'S') robot_backward();
            else if (c == 'a' || c == 'A') robot_turn_left();
            else if (c == 'd' || c == 'D') robot_turn_right();
            else if (c == 'x' || c == 'X') robot_stop();
        }

        vTaskDelay(pdMS_TO_TICKS(150)); 
    }
}