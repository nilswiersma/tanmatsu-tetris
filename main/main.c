#include <stdio.h>
#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/led.h"
#include "bsp/power.h"
#include "custom_certificates.h"
#include "driver/gpio.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_types.h"
#include "esp_log.h"
#include "hal/lcd_types.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "portmacro.h"
#include "wifi_connection.h"
#include "wifi_remote.h"
#include <time.h>

// Constants
static char const TAG[] = "tetris";

// Global variables
static size_t                       display_h_res        = 0;
static size_t                       display_v_res        = 0;
static lcd_color_rgb_pixel_format_t display_color_format = LCD_COLOR_PIXEL_FORMAT_RGB565;
static lcd_rgb_data_endian_t        display_data_endian  = LCD_RGB_DATA_ENDIAN_LITTLE;
static pax_buf_t                    fb                   = {0};
static QueueHandle_t                input_event_queue    = NULL;

// SDL_Window   *window = NULL;
// SDL_Renderer *renderer = NULL;
uint64_t time_last;

#define BASE_STEP_TIME 800
#define MIN_STEP_TIME 100

#define KEY_REPEAT_TIME 80
#define KEY_REPEAT_INITIAL_TIME 200

// Field size in blocks
#define FIELD_WIDTH 10
#define FIELD_HEIGHT 20

#define BLOCK_SIZE 20
#define FIELD_OFF_X 50
#define FIELD_OFF_Y 40

#define BLACK 0xFF000000
#define WHITE 0xFFFFFFFF
#define RED   0xFFFF0000

const uint8_t piece_colors[] = {
    0, 255, 0, // blue
    255, 0, 0, // red
    0, 0, 255, // green
    0, 255, 255, // cyan
    255, 0, 255, // purple
    255, 255, 255, // white
    255, 255, 0 // yellow
};

const uint8_t piece_rotations[] = {
    1, 2, 2, 2, 4, 4, 4
};
const int8_t piece_data[] = {
    // square block
    0, 0, -1, 0, -1, -1, 0, -1, 
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    // line block
    0, 0, -2, 0, -1, 0, 1, 0,
    0, 0, 0, 1, 0, -1, 0, -2,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    // S-block
    0, 0, -1, -1, 0, -1, 1, 0, 
    0, 0, 0, 1, 1, 0, 1, -1, 
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    // Z-block
    0, 0, -1, 0, 0, -1, 1, -1, 
    0, 0, 1, 1, 1, 0, 0, -1, 
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,

    // L-block
    0, 0, -1, 0, -1, -1, 1, 0, 
    0, 0, 0, 1, 0, -1, 1, -1, 
    0, 0, -1, 0, 1, 0, 1, 1, 
    0, 0, -1, 1, 0, 1, 0, -1, 

    // J-block
    0, 0, -1, 0, 1, 0, 1, -1, 
    0, 0, 0, 1, 0, -1, 1, 1, 
    0, 0, -1, 1, -1, 0, 1, 0, 
    0, 0, 0, 1, 0, -1, -1, -1, 

    // T-block
    0, 0, -1, 0, 0, -1, 1, 0,  
    0, 0, 0, 1, 0, -1, 1, 0, 
    0, 0, -1, 0, 0, 1, 1, 0, 
    0, 0, -1, 0, 0, 1, 0, -1
};

// Tetris state
uint8_t field[FIELD_HEIGHT][FIELD_WIDTH];
int piece_type, piece_rot, piece_x, piece_y;
int score, level, game_over, level_lines_cleared, level_step_time_ms;
// int key_pressed_right, key_pressed_left, key_pressed_down, time_last_move;

TickType_t last_tetris_iterate = 0;

void blit(void) {
    bsp_display_blit(0, 0, display_h_res, display_v_res, pax_buf_get_pixels(&fb));
}

void tetris_spawn_new_piece() {
    piece_type = rand() % 7;
    piece_rot = 0;
    piece_x = FIELD_WIDTH / 2 - 1;
    piece_y = 0;
}

void tetris_level_up() {
    level++;
    level_lines_cleared = 0;

    if (level_step_time_ms > MIN_STEP_TIME) {
        level_step_time_ms -= 200;
    }
}

void tetris_init() {
    srand(xTaskGetTickCount());

    score = 0;
    level = 1;
    game_over = 0;
    level_lines_cleared = 0;
    level_step_time_ms = BASE_STEP_TIME;
    last_tetris_iterate = xTaskGetTickCount();

    // Reset field
    for (int x = 0; x < FIELD_WIDTH; ++x) {
        for (int y = 0; y < FIELD_HEIGHT; ++y) {
            field[y][x] = 255;
        }
    }

    tetris_spawn_new_piece();

}

int tetris_is_collision() {
    for (int square = 0; square < 4; square++) {
        int x_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 0];
        int y_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 1];
        
        int abs_x = piece_x + x_off;
        int abs_y = piece_y + y_off;

        // collision with walls
        if (abs_x < 0 || abs_x >= FIELD_WIDTH) {
            return abs_x < 0 ? 1 : 2;
        }

        // collision with field blocks
        if (field[abs_y][abs_x] != 255) {
            return 3;
        }

        // when rotating and colliding with the bottom
        if (abs_y >= FIELD_HEIGHT) {
            return 4;
        }
    }
    return 0;
}

void tetris_move_left() {
    piece_x--;
    int col = tetris_is_collision();
    if (col != 2 && col > 0) {
        piece_x++;
    }
}

void tetris_move_right() {
    piece_x++;
    int col = tetris_is_collision();
    if (col != 1 && col > 0) {
        piece_x--;
    }
}

// TODO len4 can trigger game over when rotating at top
void tetris_rotate_piece() {
    piece_rot++;

    if (piece_rot >= piece_rotations[piece_type]) {
        piece_rot = 0;
    }

    // hack: check twice for case of I piece sticking out by 2 blocks
    for (int i = 0; i < 2; ++i) {
        int collision = tetris_is_collision();
        if (collision < 4) {
            if (collision == 1) {
                tetris_move_right();
                ESP_LOGI(TAG, "left wall collision during rotation");
            } else if (collision == 2) {
                tetris_move_left();
                ESP_LOGI(TAG, "right wall collision during rotation");
            }
        }
        if (collision > 2) {
            // Collided with bottom during rotation
            // move back up
            ESP_LOGI(TAG, "bottom collision");
            piece_y--;
        }
    }
}

void tetris_check_for_filled_lines() {
    int lines_cleared = 0;
    for (int y = 0; y < FIELD_HEIGHT; ++y) {
        int fill_count = 0;

        for (int x = 0; x < FIELD_WIDTH; ++x) {
            fill_count += (field[y][x] != 255);
        }
        if (fill_count == 10) {
            lines_cleared++;

            // remove line (everything above goes down one)
            for (int row2 = y; row2 > 0; row2--) {
                for (int x = 0; x < FIELD_WIDTH; ++x) {
                    field[row2][x] = field[row2 - 1][x];
                }
            }
        }
    }

    if (lines_cleared == 1) {
        score += 100 * level;
    } else if (lines_cleared == 2) {
        score += 300 * level;
    } else if (lines_cleared == 3) {
        score += 500 * level;
    } else if (lines_cleared == 4) {
        score += 800 * level;
        // TETRIS! TODO: blink lights?
    }

    level_lines_cleared += lines_cleared;
    if (level_lines_cleared >= level * 10) {
        // level up every level * 10 lines
        tetris_level_up();
    }
}

void tetris_lower_piece() {
    piece_y += 1;

    int collision = 0;

    for (int square = 0; square < 4; ++square) {
        int x_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 0];
        int y_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 1];
        
        int abs_x = piece_x + x_off;
        int abs_y = piece_y + y_off;

        if (abs_y >= 20 || field[abs_y][abs_x] != 255) {
            collision = 1;
            break;
        }
    }

    if (collision) {
        if (piece_y == 1) {
            ESP_LOGI(TAG, "game over!");
            game_over = 1;
            return;
        }

        // add to field
        piece_y -= 1;
        for (int square = 0; square < 4; ++square) {
            int x_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 0];
            int y_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 1];

            int abs_x = piece_x + x_off;
            int abs_y = piece_y + y_off;

            field[abs_y][abs_x] = piece_type;
        }

        // check for line clears
        tetris_check_for_filled_lines();

        // Spawn new piece
        tetris_spawn_new_piece();
    }

}

void tetris_draw_square(int x, int y, int state, int type) {
    if (x < 0 || y < 0 || x >= FIELD_WIDTH || y >= FIELD_HEIGHT) {
        // skip
        return;
    }

    if (state) {
        pax_draw_rect(&fb, pax_col_rgb(piece_colors[type*3+0], piece_colors[type*3+1], piece_colors[type*3+2]), FIELD_OFF_X + BLOCK_SIZE * x, FIELD_OFF_Y + BLOCK_SIZE * y, BLOCK_SIZE, BLOCK_SIZE);
        pax_outline_rect(&fb, BLACK, FIELD_OFF_X + BLOCK_SIZE * x, FIELD_OFF_Y + BLOCK_SIZE * y, BLOCK_SIZE, BLOCK_SIZE);
    } else {
        pax_draw_rect(&fb, BLACK, FIELD_OFF_X + BLOCK_SIZE * x, FIELD_OFF_Y + BLOCK_SIZE * y, BLOCK_SIZE, BLOCK_SIZE);
    }

}

void tetris_draw_field() {
    for (int x = 0; x < FIELD_WIDTH; ++x) {
        for (int y = 0; y < FIELD_HEIGHT; ++y) {
            tetris_draw_square(x, y, field[y][x] != 255, field[y][x]);
        }
    }
}

void tetris_draw_current_piece() {
    for (int square = 0; square < 4; ++square) {
        int x_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 0];
        int y_off = piece_data[piece_type * 32 + piece_rot * 8 + square * 2 + 1];

        int abs_x = piece_x + x_off;
        int abs_y = piece_y + y_off;

        tetris_draw_square(abs_x, abs_y, 1, piece_type);
    }
}

void tetris_draw_field_outlines() {
    // vertical
    pax_draw_line(&fb, RED,
        FIELD_OFF_X,
        FIELD_OFF_Y,
        FIELD_OFF_X,
        FIELD_OFF_Y + FIELD_HEIGHT * BLOCK_SIZE
    );

    pax_draw_line(&fb, RED,
        FIELD_OFF_X + FIELD_WIDTH * BLOCK_SIZE,
        FIELD_OFF_Y,
        FIELD_OFF_X + FIELD_WIDTH * BLOCK_SIZE,
        FIELD_OFF_Y + FIELD_HEIGHT * BLOCK_SIZE
    );

    // Horizontal
    pax_draw_line(&fb, RED,
        FIELD_OFF_X,
        FIELD_OFF_Y,
        FIELD_OFF_X + FIELD_WIDTH * BLOCK_SIZE,
        FIELD_OFF_Y
    );
    
    pax_draw_line(&fb, RED,
        FIELD_OFF_X,
        FIELD_OFF_Y + FIELD_HEIGHT * BLOCK_SIZE,
        FIELD_OFF_X + FIELD_WIDTH * BLOCK_SIZE,
        FIELD_OFF_Y + FIELD_HEIGHT * BLOCK_SIZE
    );
}

// (re)draw the field
int tetris_redraw(void) {

    // Black bg
    pax_background(&fb, BLACK);

    char score_str[256];
    sprintf(score_str, "Score: %d", score);
    char level_str[256];
    sprintf(level_str, "Level: %d", level);

    if (game_over) {
        pax_draw_text(&fb, WHITE, pax_font_sky_mono, 16, display_h_res / 2 - 50, display_v_res / 4 + 20 * 0, "GAME OVER");
        pax_draw_text(&fb, WHITE, pax_font_sky_mono, 16, display_h_res / 2 - 50, display_v_res / 4 + 20 * 1, score_str);
        pax_draw_text(&fb, WHITE, pax_font_sky_mono, 16, display_h_res / 2 - 50, display_v_res / 4 + 20 * 2, level_str);
        // pax_draw_text(&fb, WHITE, pax_font_sky_mono, 16, display_h_res / 2 - 50, display_v_res / 4 + 20 * 3, "(press enter to try again)");
    } else {
            // draw game components
            tetris_draw_field();
            tetris_draw_current_piece();
            tetris_draw_field_outlines();
        
            // score
            pax_draw_text(&fb, WHITE, pax_font_sky_mono, 16, FIELD_OFF_X + BLOCK_SIZE * FIELD_WIDTH + BLOCK_SIZE, FIELD_OFF_Y, score_str);
            pax_draw_text(&fb, WHITE, pax_font_sky_mono, 16, FIELD_OFF_X + BLOCK_SIZE * FIELD_WIDTH + BLOCK_SIZE, FIELD_OFF_Y + 20, level_str);
    }
    
    blit();
    return 0;
}

int tetris_move(bsp_input_navigation_key_t key) {
    switch (key) {
        case BSP_INPUT_NAVIGATION_KEY_UP:
            tetris_rotate_piece();
            break;
        case BSP_INPUT_NAVIGATION_KEY_DOWN:
            // time_last_move = time(NULL);
            // key_pressed_down = 2;
            tetris_lower_piece();
            break;
        case BSP_INPUT_NAVIGATION_KEY_RIGHT:
            // time_last_move = time(NULL);
            // key_pressed_right = 2;
            tetris_move_right();
            break;
        case BSP_INPUT_NAVIGATION_KEY_LEFT:
            // time_last_move = time(NULL);
            // key_pressed_left = 2;
            tetris_move_left();
            break;
        default:
            break;
    }
    return 0;
}

// move one line down
int tetris_check_iterate(void) {
    TickType_t now = xTaskGetTickCount();

    // int repeat = now - time_last_move >= pdMS_TO_TICKS(KEY_REPEAT_TIME);
    // int initial_repeat = now - time_last_move >= pdMS_TO_TICKS(KEY_REPEAT_INITIAL_TIME);

    if ((now - last_tetris_iterate) >= pdMS_TO_TICKS(level_step_time_ms)) {
        tetris_lower_piece();
        last_tetris_iterate = now;
        return 0;
    }
    return -1;
}


void app_main(void) {
    // Start the GPIO interrupt service
    gpio_install_isr_service(0);

    // Initialize the Non Volatile Storage service
    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        res = nvs_flash_init();
    }
    ESP_ERROR_CHECK(res);

    // Initialize the Board Support Package
    ESP_ERROR_CHECK(bsp_device_initialize());

    uint8_t led_data[] = {
        0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0xFF,
    };
    bsp_led_write(led_data, sizeof(led_data));

    // Get display parameters and rotation
    res = bsp_display_get_parameters(&display_h_res, &display_v_res, &display_color_format, &display_data_endian);
    ESP_ERROR_CHECK(res);  // Check that the display parameters have been initialized
    bsp_display_rotation_t display_rotation = bsp_display_get_default_rotation();

    // Convert ESP-IDF color format into PAX buffer type
    pax_buf_type_t format = PAX_BUF_24_888RGB;
    switch (display_color_format) {
        case LCD_COLOR_PIXEL_FORMAT_RGB565:
            format = PAX_BUF_16_565RGB;
            break;
        case LCD_COLOR_PIXEL_FORMAT_RGB888:
            format = PAX_BUF_24_888RGB;
            break;
        default:
            break;
    }

    // Convert BSP display rotation format into PAX orientation type
    pax_orientation_t orientation = PAX_O_UPRIGHT;
    switch (display_rotation) {
        case BSP_DISPLAY_ROTATION_90:
            orientation = PAX_O_ROT_CCW;
            break;
        case BSP_DISPLAY_ROTATION_180:
            orientation = PAX_O_ROT_HALF;
            break;
        case BSP_DISPLAY_ROTATION_270:
            orientation = PAX_O_ROT_CW;
            break;
        case BSP_DISPLAY_ROTATION_0:
        default:
            orientation = PAX_O_UPRIGHT;
            break;
    }

    // Initialize graphics stack
    pax_buf_init(&fb, NULL, display_h_res, display_v_res, format);
    pax_buf_reversed(&fb, display_data_endian == LCD_RGB_DATA_ENDIAN_BIG);
    pax_buf_set_orientation(&fb, orientation);

    // Get input event queue from BSP
    ESP_ERROR_CHECK(bsp_input_get_queue(&input_event_queue));

    pax_background(&fb, WHITE);
    pax_draw_text(&fb, BLACK, pax_font_sky_mono, 16, 0, 0, "Welcome to tetris!");
    blit();
    vTaskDelay(pdMS_TO_TICKS(500));

    tetris_init();

    ESP_LOGI(TAG, "Hello %s", "world");

    while (1) {
        bsp_input_event_t event;

        // drop messages if buttons are being spammed
        while (uxQueueMessagesWaiting(input_event_queue) > 3) {
            ESP_LOGI(TAG, "Queue waiting: %d, dropping down to 3!", uxQueueMessagesWaiting(input_event_queue));
            if (xQueueReceive(input_event_queue, &event, portMAX_DELAY) != pdTRUE) {
                break;
            }
        }

        tetris_check_iterate();
        tetris_redraw();

        if (xQueueReceive(input_event_queue, &event, pdMS_TO_TICKS(5)) == pdTRUE) {
            switch (event.type) {
                case INPUT_EVENT_TYPE_NAVIGATION: {
                    ESP_LOGI(TAG, "Navigation event %0" PRIX32 ": %s", (uint32_t)event.args_navigation.key,
                        event.args_navigation.state ? "pressed" : "released");
                    
                    if (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_F1) {
                        bsp_device_restart_to_launcher();
                    }
                    if (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_F2) {
                        bsp_input_set_backlight_brightness(0);
                    }
                    if (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_F3) {
                        bsp_input_set_backlight_brightness(100);
                    }

                    if (
                        event.args_navigation.state && (
                            event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_UP || 
                            event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_DOWN|| 
                            event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_LEFT || 
                            event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_RIGHT 
                        )
                    ) {
                        tetris_move(event.args_navigation.key);
                        tetris_redraw();
                    }
                    
                    break;
                }
                
                case INPUT_EVENT_TYPE_NONE:
                case INPUT_EVENT_TYPE_KEYBOARD:
                case INPUT_EVENT_TYPE_ACTION:
                case INPUT_EVENT_TYPE_SCANCODE:
                case INPUT_EVENT_TYPE_LAST:
                    // ignore
                    break;
            }
        }
    }
}
