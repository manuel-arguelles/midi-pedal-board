/**
 * Midi board.
 *
 * This program is free software: you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GPIO_INPUT_IO_0 CONFIG_GPIO_INPUT_0
#define GPIO_INPUT_IO_1 CONFIG_GPIO_INPUT_1
#define GPIO_INPUT_IO_2 CONFIG_GPIO_INPUT_2
#define GPIO_INPUT_IO_3 CONFIG_GPIO_INPUT_3
#define GPIO_INPUT_IO_4 CONFIG_GPIO_INPUT_4
#define GPIO_INPUT_IO_5 CONFIG_GPIO_INPUT_5
#define GPIO_INPUT_IO_6 CONFIG_GPIO_INPUT_6
#define GPIO_INPUT_IO_7 CONFIG_GPIO_INPUT_7

#define GPIO_INPUT_PIN_SEL                                                     \
    ((1ULL << GPIO_INPUT_IO_0) | (1ULL << GPIO_INPUT_IO_1) |                   \
     (1ULL << GPIO_INPUT_IO_2) | (1ULL << GPIO_INPUT_IO_3) |                   \
     (1ULL << GPIO_INPUT_IO_4) | (1ULL << GPIO_INPUT_IO_5) |                   \
     (1ULL << GPIO_INPUT_IO_6) | (1ULL << GPIO_INPUT_IO_7))

#define ESP_INTR_FLAG_DEFAULT 0

#define NOTE_OFF 0x80
#define NOTE_ON 0x90

#define BUTTONS 8
#define BASE_NOTE 65

enum interface_count {
#if CFG_TUD_MIDI
    ITF_NUM_MIDI = 0,
    ITF_NUM_MIDI_STREAMING,
#endif
    ITF_COUNT
};

enum usb_endpoints {
    EP_EMPTY = 0,
#if CFG_TUD_MIDI
    EPNUM_MIDI,
#endif
};

#define TUSB_DESCRIPTOR_TOTAL_LEN                                              \
    (TUD_CONFIG_DESC_LEN + CFG_TUD_MIDI * TUD_MIDI_DESC_LEN)

static const char *s_str_desc[5] = {
    (char[]){0x09, 0x04}, "Midi board",  "Midi board device",
    "12345666",           "MIDI device",
};

static const uint8_t s_midi_cfg_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, TUSB_DESCRIPTOR_TOTAL_LEN, 0, 100),
    TUD_MIDI_DESCRIPTOR(ITF_NUM_MIDI, 4, EPNUM_MIDI, (0x80 | EPNUM_MIDI), 64),
};

#if (TUD_OPT_HIGH_SPEED)
static const uint8_t s_midi_hs_cfg_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, TUSB_DESCRIPTOR_TOTAL_LEN, 0, 100),
    TUD_MIDI_DESCRIPTOR(ITF_NUM_MIDI, 4, EPNUM_MIDI, (0x80 | EPNUM_MIDI), 512),
};
#endif

static QueueHandle_t gpio_evt_queue = NULL;

static uint8_t current_state[BUTTONS] = {0, 0, 0, 0, 0, 0, 0, 0};

static uint8_t pin_to_note(uint32_t pin) {
    uint8_t note = BASE_NOTE;

    switch (pin) {
    case GPIO_INPUT_IO_0:
        break;
    case GPIO_INPUT_IO_1:
        note = note + 1;
        break;
    case GPIO_INPUT_IO_2:
        note = note + 2;
        break;
    case GPIO_INPUT_IO_3:
        note = note + 3;
        break;
    case GPIO_INPUT_IO_4:
        note = note + 4;
        break;
    case GPIO_INPUT_IO_5:
        note = note + 5;
        break;
    case GPIO_INPUT_IO_6:
        note = note + 6;
        break;
    case GPIO_INPUT_IO_7:
        note = note + 7;
        break;
    default:
        note = BASE_NOTE;
    }

    return note;
}

static void IRAM_ATTR gpio_isr_handler(void *pin) {
    uint32_t gpio_number = (uint32_t)pin;

    xQueueSendFromISR(gpio_evt_queue, &gpio_number, NULL);
}

static void read_gpio_events(void *arg) {
    uint32_t gpio_number;

    while (1) {
        if (xQueueReceive(gpio_evt_queue, &gpio_number, portMAX_DELAY)) {
            static uint8_t const cable_num = 0;
            static uint8_t const channel = 0;

            int level = gpio_get_level(gpio_number);

            if (tud_midi_mounted()) {
                const uint8_t note = pin_to_note(gpio_number);
                const uint8_t index = note % BASE_NOTE;

                if ((level == 1) && (current_state[index] == 0)) {
                    uint8_t note_on[3] = {NOTE_ON | channel, note, 127};

                    tud_midi_stream_write(cable_num, note_on, 3);
                    current_state[index] = 1;
                }

                if ((level == 0) && (current_state[index] = 1)) {
                    uint8_t note_off[3] = {NOTE_OFF | channel, note, 0};

                    tud_midi_stream_write(cable_num, note_off, 3);
                    current_state[index] = 0;
                }
            }
        }
    }
}

static void midi_reader(void *arg) {
    while (1) {
        vTaskDelay(1);

        while (tud_midi_available()) {
            uint8_t packet[4];

            tud_midi_packet_read(packet);
        }
    }
}

void app_main(void) {
    gpio_config_t io_conf = {};
    tinyusb_config_t tusb_conf = TINYUSB_DEFAULT_CONFIG();

    tusb_conf.descriptor.string = s_str_desc;
    tusb_conf.descriptor.string_count =
        sizeof(s_str_desc) / sizeof(s_str_desc[0]);
    tusb_conf.descriptor.full_speed_config = s_midi_cfg_desc;
#if (TUD_OPT_HIGH_SPEED)
    tusb_conf.descriptor.high_speed_config = s_midi_hs_cfg_desc;
    tusb_conf.descriptor.qualifier = NULL;
#endif

    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_conf));

    io_conf.intr_type = GPIO_INTR_ANYEDGE;
    io_conf.pin_bit_mask = GPIO_INPUT_PIN_SEL;
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pull_up_en = GPIO_PULLUP_ENABLE;

    gpio_config(&io_conf);

    gpio_evt_queue = xQueueCreate(10, sizeof(uint32_t));

    xTaskCreate(read_gpio_events, "Read gpio events", 2048, NULL, 10, NULL);

    gpio_install_isr_service(ESP_INTR_FLAG_DEFAULT);

    gpio_isr_handler_add(GPIO_INPUT_IO_0, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_0);
    gpio_isr_handler_add(GPIO_INPUT_IO_1, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_1);
    gpio_isr_handler_add(GPIO_INPUT_IO_2, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_2);
    gpio_isr_handler_add(GPIO_INPUT_IO_3, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_3);
    gpio_isr_handler_add(GPIO_INPUT_IO_4, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_4);
    gpio_isr_handler_add(GPIO_INPUT_IO_5, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_5);
    gpio_isr_handler_add(GPIO_INPUT_IO_6, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_6);
    gpio_isr_handler_add(GPIO_INPUT_IO_7, gpio_isr_handler,
                         (void *)GPIO_INPUT_IO_7);

    xTaskCreate(midi_reader, "Midi events reader", 4 * 1024, NULL, 5, NULL);
}
