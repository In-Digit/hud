#ifndef UI_MAINSCREEN_H
#define UI_MAINSCREEN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "lvgl.h"

/* ============================================================================
 *  ПАРАМЕТРЫ ЛИНИЙ И ЦВЕТОВ
 * ========================================================================== */

#define LINE_W_CONTOUR          10          // толщина ярких контурных линий
#define LINE_W_SHADOW           8           // толщина линий теней
#define LINE_W_TICK_LONG        3           // длинная вешка
#define LINE_W_TICK_MEDIUM      2           // средняя вешка
#define LINE_W_TICK_SHORT       2           // короткая вешка
#define LINE_W_INDICATOR        20          // толщина фоновых индикаторных линий
#define LINE_W_INDICATOR_BRIGHT (LINE_W_INDICATOR - 4)  // толщина ярких индикаторов
#define LINE_W_TOP_CONTOUR      6           // толщина верхнего контура
#define LINE_W_FUEL_MATRIX      6           // толщина линий топливной матрицы

/* Цвета по умолчанию (HEX) */
#define COLOR_CONTOUR           0x0088FF    // контур
#define COLOR_SHADOW            0x446688    // тень
#define COLOR_TICK_LONG         0x00FFFF    // длинные вешки
#define COLOR_TICK_MEDIUM       0x00FFFF    // средние вешки
#define COLOR_TICK_SHORT        0x00FFFF    // короткие вешки
#define COLOR_INDICATOR         0x00FFFF    // индикаторы
#define COLOR_TOP_CONTOUR       0x0088FF    // верхний контур
#define COLOR_FUEL              0x00FF00    // топливо (начальный цвет)
#define DIM_FACTOR              200         // степень затемнения фоновых элементов

/* ============================================================================
 *  РЕЖИМЫ АНИМАЦИИ И ПАРАМЕТРЫ ДИОДОВ
 * ========================================================================== */

#define ANIM_MODE_WAVE   0          // волна из одной вешки
#define ANIM_MODE_SINGLE 1          // одиночный полёт (устаревший)
#define ANIM_MODE_SALVO  2          // залповый режим (по умолчанию)
#define ANIM_MODE        ANIM_MODE_SALVO

#define SALVO_INTERVAL_MS        2000       // интервал между залпами
#define SALVO_DIODES_PER_SCALE   14

#define FLY_DIODES_COUNT        28          // всего диодов (14 спидометр + 14 тахометр)
#define FLY_ANIM_BACK_DURATION  250         // длительность обратного полёта (мс)
#define FLY_DIODE_SIZE          2           // размер диода в пикселях
#define FLY_AURA_MAX            20          // максимальный радиус ауры диода
#define WAVE_INTERVAL_MS        70          // шаг между запусками диодов в волне

#define FLY_DURATION_AT_ZERO    1800        // длительность полёта при 0 км/ч / 0 об/мин
#define FLY_DURATION_AT_MAX     500         // длительность полёта при 130 км/ч / 6500 об/мин

/* ============================================================================
 *  МАЯЧКИ, МЕТКИ, ИНДИКАТОРЫ
 * ========================================================================== */

#define BEACON_SIZE             2           // размер маячка-стрелки
#define BEACON_AURA             20          // аура маячка
#define LABEL_COUNT             14          // количество текстовых меток вешек (0-120, 0-6)

/* Координаты индикаторов (температура, вентилятор, расход) */
#define IND_COOLANT_TEMP_LEFT_X   90.97f
#define IND_COOLANT_TEMP_RIGHT_X 266.15f
#define IND_COOLANT_TEMP_Y_LEFT  48.49f
#define IND_COOLANT_TEMP_Y_RIGHT 24.23f

#define IND_FAN_SPEED_LEFT_X      757.85f
#define IND_FAN_SPEED_RIGHT_X     933.03f
#define IND_FAN_SPEED_Y_LEFT     24.23f
#define IND_FAN_SPEED_Y_RIGHT    48.49f

#define IND_INST_FUEL_LEFT_X      338.0f
#define IND_INST_FUEL_RIGHT_X     686.0f
#define IND_INST_FUEL_Y           57.0f

/* Топливная матрица */
#define FUEL_SEGMENTS_COUNT     10
#define FUEL_TOTAL_LENGTH       690         // суммарная длина всех сегментов
#define FUEL_TANK_CAPACITY_X10  550         // 55.0 л в десятых долях

/* ============================================================================
 *  ОПОРНЫЕ ТОЧКИ ЛОМАНОЙ (СПИДОМЕТР)
 * ========================================================================== */

#define SP_X1_START 416.0f
#define SP_Y1_START 513.0f
#define SP_X2_START 133.0f
#define SP_Y2_START 513.0f
#define SP_X3_START 77.0f
#define SP_Y3_START 471.0f
#define SP_X3_END   0.0f
#define SP_Y3_END   330.0f

#define SP_L1 283.0f
#define SP_L2 70.0f
#define SP_L3 160.66f

/* ============================================================================
 *  ОПОРНЫЕ ТОЧКИ ЛОМАНОЙ (ТАХОМЕТР)
 * ========================================================================== */

#define TACH_X1_START 608.0f
#define TACH_Y1_START 513.0f
#define TACH_X2_START 891.0f
#define TACH_Y2_START 513.0f
#define TACH_X3_START 947.0f
#define TACH_Y3_START 471.0f
#define TACH_X3_END   1024.0f
#define TACH_Y3_END   330.0f

#define TACH_L1 283.0f
#define TACH_L2 70.0f
#define TACH_L3 160.66f

/* ============================================================================
 *  ГРАНИЦЫ ЗНАЧЕНИЙ ДАТЧИКОВ (локальные, для внутреннего использования)
 * ========================================================================== */

#define FIONA_SPEED_MAX         130
#define FIONA_RPM_MAX           6500
#define FIONA_COOLANT_TEMP_MIN  -30
#define FIONA_COOLANT_TEMP_MAX  130
#define FIONA_FAN_SPEED_MAX     255
#define FIONA_INST_FUEL_MAX     30
#define FIONA_FUEL_LEVEL_MAX    550     // 55.0 л в десятых долях

/* ============================================================================
 *  ЭКРАННЫЙ ОБЪЕКТ И ДОЧЕРНИЕ ОБЪЕКТЫ
 * ========================================================================== */

extern lv_obj_t * ui_mainScreen;
extern lv_obj_t * ui_LabelFuel;
extern lv_obj_t * ui_LabelSpeedDigit;
extern lv_obj_t * ui_LabelTaho;
extern lv_obj_t * ui_LabelTime;
extern lv_obj_t * ui_LabelRashod;
extern lv_obj_t * ui_LabelTempNum;
extern lv_obj_t * ui_LabelVentPWM;
extern lv_obj_t * ui_LabelDashStatusDown;
extern lv_obj_t * ui_LabelOdo;
extern lv_obj_t * ui_LabelDeyOdo;
extern lv_obj_t * ui_LabelInfoLeft;
extern lv_obj_t * ui_LabelInfoRight;

extern lv_obj_t * ui_ImageSpeed;
extern lv_obj_t * ui_ImageWiFi;
extern lv_obj_t * ui_ImageGPS;
extern lv_obj_t * ui_ImageServerOn;
extern lv_obj_t * ui_ImageCat;
extern lv_obj_t * ui_ImageESPConnect;

extern lv_obj_t * ui_ContainerReFuel;
extern lv_obj_t * ui_ContainerClimat;

extern lv_obj_t * ui_ArcVolume;    // <-- добавлено

/* ============================================================================
 *  ПУБЛИЧНЫЕ ФУНКЦИИ
 * ========================================================================== */

void ui_mainScreen_screen_init(void);
void ui_mainScreen_screen_destroy(void);

void fiona_set_speed(uint16_t speed);
void fiona_set_rpm(uint16_t rpm);
void fiona_set_coolant_temp(int16_t temp);
void fiona_set_fan_speed(uint8_t speed);
void fiona_set_instant_fuel(uint8_t rate);
void fiona_set_fuel_level(uint16_t level_liters);

void fiona_set_speed_shadow_color(uint32_t color);
void fiona_set_tach_shadow_color(uint32_t color);
void fiona_set_event_indicators(bool on);

/** Индикатор передачи АКПП: 4 диагонали вокруг шкалы топлива.
 *  color — цвет тахометра; confidence<60 -> 50% яркости; gear 0 -> погашены. */
void fiona_set_gear(uint8_t gear, uint8_t confidence, uint32_t color);

/** Индикатор усталости (правый, зеркально ОЖ).
 *  ratio = часы/порог DEMAND; trip_sec — время поездки; show — мигание. */
void fiona_set_fatigue(float ratio, uint32_t color, uint32_t trip_sec, bool show);

void fiona_set_time_digit(const char * time_str);
void fiona_set_instant_fuel_text(uint8_t rate_lh, uint8_t rate_l100);
void fiona_set_status_down(const char * text);
void fiona_set_odo_text(const char * text);
void fiona_set_day_odo_text(const char * text);
void fiona_set_info_left(const char * text);
void fiona_set_info_right(const char * text);

/* Многострочные инфополя: 9 строк, каждому значению своя (0..8). */
void fiona_set_info_left_line(int idx, const char *text);
void fiona_set_info_right_line(int idx, const char *text);

void fiona_set_image_speed(bool visible);
void fiona_set_image_wifi(bool active);
void fiona_set_image_gps(bool active);
void fiona_set_image_server(bool active);
void fiona_set_image_cat(bool visible);
void fiona_set_image_esp(bool visible);

void fiona_set_speed_digit_color(uint32_t color);
void fiona_set_rpm_digit_color(uint32_t color);
void fiona_set_time_color(uint32_t color);
void fiona_set_coolant_temp_digit_color(uint32_t color);
void fiona_set_fan_digit_color(uint32_t color);
void fiona_set_instant_fuel_digit_color(uint32_t color);
void fiona_set_info_left_color(uint32_t color);
void fiona_set_info_right_color(uint32_t color);
void fiona_set_odo_color(uint32_t color);
void fiona_set_day_odo_color(uint32_t color);
void fiona_set_status_down_color(uint32_t color);
void fiona_set_speed_ticks_color(uint32_t color);
void fiona_set_rpm_ticks_color(uint32_t color);

void fiona_set_speed_digit(uint8_t speed);
void fiona_set_rpm_digit(uint16_t rpm);
void fiona_set_coolant_temp_digit(int16_t temp);
void fiona_set_fan_digit(uint8_t speed);
void fiona_set_instant_fuel_digit(uint8_t rate_lh, uint8_t rate_l100);
void fiona_set_fuel_digit(uint8_t level);
void fiona_set_odo(uint32_t odo);
void fiona_set_day_odo(uint16_t day_odo);
void fiona_set_cat_mode(uint8_t mode);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /* UI_MAINSCREEN_H */