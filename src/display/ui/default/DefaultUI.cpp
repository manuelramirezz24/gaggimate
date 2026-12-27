#include "DefaultUI.h"

#include <WiFi.h>
#include <display/core/Controller.h>
#include <display/core/ProfileImage.h>
#include <display/core/process/BrewProcess.h>
#include <display/core/process/Process.h>
#include <display/core/zones.h>
#ifndef GAGGIMATE_SIM // hardware panel drivers are device-only
#include <display/drivers/AmoledDisplayDriver.h>
#include <display/drivers/LilyGoDriver.h>
#include <display/drivers/WaveshareDriver.h>
#include <display/drivers/common/LV_Helper.h>
#endif
#include <cmath>
#include <display/main.h>
#include <display/plugins/SmartDosePlugin.h>
#ifndef GAGGIMATE_SIM
#include <display/plugins/BLEScalePlugin.h>
#endif
#include <display/ui/utils/effects.h>
#include <esp32-hal-psram.h>
#include <utility>

#include "esp_sntp.h"

#include <display/ui/default/eez/images.h>
#include <display/ui/default/eez/ui.h>

static EffectManager effect_mgr;

static constexpr uint32_t STARTUP_FADE_MS = 1000; // start screen fade-in duration on power-up

static constexpr int32_t GAUGE_TICK_LONG = 25;      // meter tick length on most screens
static constexpr int32_t GAUGE_TICK_SHORT = 10;     // shortened tick length on profile / new-menu screens
static constexpr uint32_t GAUGE_TICK_ANIM_MS = 300; // tick length transition duration
static constexpr int16_t GAUGE_SETPOINT_INSIDE_PIVOT_X = -195;

static void applyGaugeSetpointVisibility(lv_obj_t *obj, bool inside) {
    if (lv_obj_check_type(obj, &lv_meter_class)) {
        auto *meter = reinterpret_cast<lv_meter_t *>(obj);
        for (auto *indicator = static_cast<lv_meter_indicator_t *>(_lv_ll_get_head(&meter->indicator_ll)); indicator != nullptr;
             indicator = static_cast<lv_meter_indicator_t *>(_lv_ll_get_next(&meter->indicator_ll, indicator))) {
            if (indicator->type == LV_METER_INDICATOR_TYPE_NEEDLE_IMG) {
                const bool isInsideIndicator = indicator->type_data.needle_img.src == &img_indicator_small_inside;
                indicator->opa = inside == isInsideIndicator ? LV_OPA_COVER : LV_OPA_TRANSP;
                lv_obj_invalidate(obj);
            }
        }
    }

    const uint32_t childCount = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < childCount; i++)
        applyGaugeSetpointVisibility(lv_obj_get_child(obj, i), inside);
}

// Profile, menu and info screens, plus the status screen in chart mode, show shortened meter ticks.
static bool isShortTickScreen(ScreensEnum s, bool chartMode) {
    return s == SCREEN_ID_MENU_SCREEN_NEW || s == SCREEN_ID_INFO_SCREEN || s == SCREEN_ID_NEW_PROFILE_SCREEN ||
           (chartMode && s == SCREEN_ID_STATUS_SCREEN);
}

// Format a millisecond duration as "m:ss" for the brew/profile time labels.
static void formatDuration(unsigned long ms, char *buf, size_t len) {
    const double seconds = ms / 1000.0;
    const int minutes = static_cast<int>(seconds / 60.0);
    const int secs = static_cast<int>(seconds) % 60;
    snprintf(buf, len, "%d:%02d", minutes, secs);
}

static float clampPercentage(float pct) { return pct < 0.0f ? 0.0f : (pct > 100.0f ? 100.0f : pct); }
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
static lv_obj_t *portraitLabel(lv_obj_t *parent, const char *text, lv_coord_t x, lv_coord_t y,
                               lv_coord_t width, lv_coord_t height, const lv_font_t *font,
                               lv_color_t color, lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, width, height);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
    lv_obj_set_style_text_align(label, align, LV_PART_MAIN);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    return label;
}

static lv_obj_t *portraitButton(lv_obj_t *parent, const char *text, lv_coord_t x, lv_coord_t y,
                                lv_coord_t width, lv_coord_t height, lv_color_t background,
                                lv_event_cb_t callback, void *userData, uint8_t fontSize = 16) {
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(button, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(button, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, background, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x087F8C), LV_PART_MAIN | LV_STATE_PRESSED);
    if (callback != nullptr)
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, userData);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, width - 6);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    const lv_font_t *buttonFont = fontSize >= 20 ? &lv_font_montserrat_20
                                  : fontSize >= 16 ? &lv_font_montserrat_16
                                                   : &lv_font_montserrat_14;
    lv_obj_set_style_text_font(label, buttonFont, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(0xF3F7FA), LV_PART_MAIN);
    lv_obj_center(label);
    return button;
}
#endif


// Shot chart styling, after the community concept UI: thin lines, endpoint dot, no grid or fill.
// Theme color slots (Pressure, Progress, Temperature, Warning) so the chart matches the rest of the UI.
static constexpr int SHOT_THEME_COLORS[SHOT_SERIES_COUNT] = {7, 7, 2, 2, 6, 8};
static constexpr int SHOT_GUIDE_COLOR = 3; // theme SemiDark, for the baseline and phase markers
static constexpr lv_coord_t SHOT_DOT_RADIUS = 3;
static constexpr bool SHOT_IS_TARGET[SHOT_SERIES_COUNT] = {false, true, false, true, false, false};
static constexpr lv_coord_t SHOT_CHART_SCALE = 1000;    // every series is normalised to 0..1000 of its own range
static constexpr float SHOT_FLOW_RANGE_DEFAULT = 12.0f; // bar / ml/s
static constexpr float SHOT_WEIGHT_RANGE_DEFAULT = 50.0f;
static constexpr float SHOT_TEMP_RANGE = 10.0f; // profile temperature centred, ±10 °C
static constexpr uint32_t SHOT_ZOOM_ANIM_MS = 400;
static constexpr int32_t SHOT_ZOOM_ANIM_STEPS = 1000;

// Pressure teal and flow pink as in the web UI's profile chart, deepened where the profile card is light (dark themes).
static constexpr uint32_t PROFILE_COLORS[3][2] = {{0x2a8f8f, 0xe05a5a}, {0x4bc0c0, 0xffc0c0}, {0x2a8f8f, 0xe05a5a}};
static constexpr lv_coord_t PROFILE_LINE_WIDTH = 4;     // limit lines draw dashed and thinner
static constexpr float PROFILE_CHART_STEP = 0.1f;       // s, matches the web UI profile chart
static constexpr float PROFILE_CHART_MIN_RANGE = 10.0f; // bar / ml/s

static float applyEasing(float t, TransitionType type) {
    if (t <= 0.0f)
        return 0.0f;
    if (t >= 1.0f)
        return 1.0f;
    switch (type) {
    case TransitionType::LINEAR:
        return t;
    case TransitionType::EASE_IN:
        return t * t;
    case TransitionType::EASE_OUT:
        return 1.0f - (1.0f - t) * (1.0f - t);
    case TransitionType::EASE_IN_OUT:
        return t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * (1.0f - t) * (1.0f - t);
    default:
        return 1.0f;
    }
}

static lv_coord_t scaleShotValue(float value, float min, float max) {
    const int32_t scaled = lroundf((value - min) / (max - min) * SHOT_CHART_SCALE);
    return static_cast<lv_coord_t>(LV_CLAMP(0, scaled, SHOT_CHART_SCALE));
}

// Grow a range in whole steps until it fits value.
static float growShotRange(float range, float value, float step) {
    while (value > range)
        range += step;
    return range;
}

// Shared look of the live shot chart and the profile preview chart: thin lines, no grid, baseline and phase markers.
static void styleTrendChart(lv_obj_t *chart, uint16_t points) {
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, points);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, SHOT_CHART_SCALE);
    lv_chart_set_div_line_count(chart, 0, 0);
    lv_obj_set_style_border_opa(chart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_line_width(chart, 0, LV_PART_MAIN);
    // Inset the plot by the dot radius so endpoint dots at the edges aren't clipped by the chart bounds.
    lv_obj_set_style_pad_all(chart, SHOT_DOT_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_left(chart, 0, LV_PART_MAIN);
    lv_obj_set_style_line_width(chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);
}

// The chart shares one line descriptor across all series, so set every field each segment.
static void styleTrendLine(lv_draw_line_dsc_t *line, bool secondary, lv_coord_t width = 2) {
    line->dash_width = secondary ? width + 1 : 0;
    line->dash_gap = secondary ? width + 1 : 0;
    line->opa = secondary ? LV_OPA_60 : LV_OPA_COVER;
    line->width = secondary ? width * 3 / 4 : width;
}

// Drawn before the series so the guides sit behind the lines.
static void drawTrendGuides(lv_event_t *e, int theme, const bool *phaseMarks, int markCount, int pointCount) {
    lv_obj_t *chart = lv_event_get_target(e);
    lv_draw_ctx_t *drawCtx = lv_event_get_draw_ctx(e);
    lv_area_t content;
    lv_obj_get_content_coords(chart, &content);
    const lv_coord_t width = lv_obj_get_content_width(chart);
    const lv_coord_t bottom = content.y1 + lv_obj_get_content_height(chart);

    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(theme_colors[theme][SHOT_GUIDE_COLOR]);
    line.width = 1;
    line.opa = LV_OPA_40;
    const lv_point_t baseStart = {content.x1, bottom};
    const lv_point_t baseEnd = {content.x2, bottom};
    lv_draw_line(drawCtx, &line, &baseStart, &baseEnd);

    line.opa = LV_OPA_30;
    line.dash_width = 2;
    line.dash_gap = 3;
    for (int i = 0; i < markCount; i++) {
        if (!phaseMarks[i])
            continue;
        const lv_coord_t x = static_cast<lv_coord_t>(content.x1 + width * i / (pointCount - 1));
        const lv_point_t top = {x, content.y1};
        const lv_point_t base = {x, bottom};
        lv_draw_line(drawCtx, &line, &top, &base);
    }
}

// EEZ string setters allocate a fresh StringRef on the LVGL heap each call; skip unchanged text to cut churn.
static bool stringChanged(const char *current, const char *next) {
    return current == nullptr || next == nullptr || strcmp(current, next) != 0;
}

int16_t calculate_angle(int set_temp, int range, int offset) {
    const double percentage = static_cast<double>(set_temp) / static_cast<double>(MAX_TEMP);
    return (percentage * ((double)range)) - range / 2 - offset;
}

void DefaultUI::reloadProfiles() { profileLoaded = 0; }

DefaultUI::DefaultUI(Controller *controller, Driver *driver, PluginManager *pluginManager)
    : controller(controller), panelDriver(driver), pluginManager(pluginManager) {
    setupPanel();
    xTaskCreatePinnedToCore(loopTask, "DefaultUI::loop", configMINIMAL_STACK_SIZE * 6, this, 1, &taskHandle, 1);
}

void DefaultUI::init() {
    profileManager = controller->getProfileManager();
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
    if (shotHistory == nullptr)
        shotHistory = static_cast<ShotSample *>(ps_malloc(SHOT_HISTORY_POINTS * sizeof(ShotSample)));
    resetShotChart(controller->getTargetTemp(), 0.0f);
    portraitReady = true;
    rerender = true;
#endif
    auto triggerRender = [this](Event const &) { rerender = true; };
    pluginManager->on("boiler:currentTemperature:change", [=](Event const &event) {
        int newTemp = static_cast<int>(event.getFloat("value"));
        if (newTemp != currentTemp) {
            currentTemp = newTemp;
            rerender = true;
        }
    });
    pluginManager->on("boiler:pressure:change", [=](Event const &event) {
        float newPressure = event.getFloat("value");
        if (round(newPressure * 10.0f) != round(pressure * 10.0f)) {
            pressure = newPressure;
            rerender = true;
        }
    });
    pluginManager->on("boiler:targetTemperature:change", [=](Event const &event) {
        int newTemp = static_cast<int>(event.getFloat("value"));
        if (newTemp != targetTemp) {
            targetTemp = newTemp;
            rerender = true;
        }
    });
    pluginManager->on("boiler:targetSteamTemperature:change", [=](Event const &event) {
        int newTemp = static_cast<int>(event.getFloat("value"));
        if (newTemp != targetSteamTemp) {
            targetTemp = newTemp;
            rerender = true;
        }
    });
    pluginManager->on("controller:targetVolume:change", [this](Event const &event) { rerender = true; });
    pluginManager->on("controller:targetDuration:change", [this](Event const &event) { rerender = true; });
    pluginManager->on("controller:grindDuration:change", [this](Event const &event) { rerender = true; });
    pluginManager->on("controller:grindVolume:change", [this](Event const &event) { rerender = true; });
    pluginManager->on("controller:grind:end", triggerRender);
    pluginManager->on("controller:grind:start", triggerRender);
    pluginManager->on("controller:process:end", triggerRender);
    pluginManager->on("controller:process:start", triggerRender);
    pluginManager->on("boiler:steamHeater:activate", triggerRender);
    pluginManager->on("boiler:steamHeater:deactivate", triggerRender);
    pluginManager->on("controller:mode:change", [this](Event const &event) {
        mode = event.getInt("value");
        if (mode >= MODE_STANDBY && mode <= MODE_GRIND)
            changeScreen(screenForMode(mode));
    });
    pluginManager->on("settings:changed", [this](Event const &) {
        if (welcomeActive && controller->getSettings().isSetupDone())
            onWelcomeContinue();
    });
    pluginManager->on("controller:brew:start", [this](Event const &event) { changeScreen(SCREEN_ID_STATUS_SCREEN); });
    pluginManager->on("controller:brew:clear", [this](Event const &event) {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
        if (currentScreen == SCREEN_ID_STATUS_SCREEN)
            changeScreen(SCREEN_ID_BREW_SCREEN);
#else
        if (eez_flow_get_current_screen() == SCREEN_ID_STATUS_SCREEN)
            changeScreen(SCREEN_ID_BREW_SCREEN);
#endif
    });
    pluginManager->on("controller:bluetooth:waiting", [this](Event const &) {
        waitingForController = true;
        rerender = true;
    });
    pluginManager->on("controller:brew:confirm", [this](Event const &) {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
        if (currentScreen != SCREEN_ID_BREW_SCREEN)
            changeScreen(SCREEN_ID_BREW_SCREEN);
#else
        if (eez_flow_get_current_screen() != SCREEN_ID_BREW_SCREEN)
            changeScreen(SCREEN_ID_BREW_SCREEN);
#endif
        setBrewConfirmVisible(true);
    });
    // Answered elsewhere (web UI, other client): drop the overlay.
    pluginManager->on("controller:brew:confirm:cancel", [this](Event const &) { setBrewConfirmVisible(false); });
    pluginManager->on("controller:brew:start", [this](Event const &) { setBrewConfirmVisible(false); });
    pluginManager->on("controller:bluetooth:connect", [this](Event const &) {
        waitingForController = false;
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
        if (currentScreen == SCREEN_ID_STANDBY_SCREEN && !controller->getSystemInfo().protocolMismatch &&
            !initialized) {
#else
        if (eez_flow_get_current_screen() == SCREEN_ID_STANDBY_SCREEN && !controller->getSystemInfo().protocolMismatch &&
            !initialized) {
#endif
            ::Settings &settings = controller->getSettings();
            if (settings.getStartupMode() == MODE_BREW) {
                changeScreen(SCREEN_ID_BREW_SCREEN);
            } else {
                standbyEnterTime = ::millis();
            }
        }
        initialized = true;
        pressureAvailable = controller->getSystemInfo().capabilities.pressure;
        rerender = true;
    });
    pluginManager->on("controller:bluetooth:disconnect", [this](Event const &) {
        waitingForController = true;
        rerender = true;
    });
    pluginManager->on("controller:wifi:connect", [this](Event const &event) {
        rerender = true;
        apActive = event.getInt("AP");
    });
    pluginManager->on("ota:update:start", [this](Event const &) {
        rerender = true;
        changeScreen(SCREEN_ID_STANDBY_SCREEN);
    });
    pluginManager->on("ota:update:end", [this](Event const &) {
        rerender = true;
        changeScreen(SCREEN_ID_STANDBY_SCREEN);
    });
    pluginManager->on("ota:update:status", [this](Event const &event) {
        rerender = true;
        updateAvailable = event.getInt("value");
    });
    pluginManager->on("controller:error", [this](Event const &) {
        rerender = true;
        changeScreen(SCREEN_ID_STANDBY_SCREEN);
    });
    pluginManager->on("controller:protocol:mismatch", [this](Event const &) {
        // Incompatible firmware on the other end: control is inhibited (OTA only),
        // so surface it on the standby screen like a runaway error.
        rerender = true;
        changeScreen(SCREEN_ID_STANDBY_SCREEN);
    });
    pluginManager->on("controller:autotune:start", [this](Event const &) { changeScreen(SCREEN_ID_STANDBY_SCREEN); });
    pluginManager->on("controller:autotune:result", [this](Event const &) { changeScreen(SCREEN_ID_STANDBY_SCREEN); });

    pluginManager->on("profiles:profile:select", [this](Event const &event) {
        reloadProfiles();
        rerender = true;
    });
    pluginManager->on("profiles:profile:favorite", [this](Event const &event) { reloadProfiles(); });
    pluginManager->on("profiles:profile:unfavorite", [this](Event const &event) { reloadProfiles(); });
    pluginManager->on("profiles:profile:save", [this](Event const &event) { reloadProfiles(); });
    pluginManager->on("profiles:image:change", [this](Event const &) {
        imageGeneration++;
        reloadProfiles();
        rerender = true;
    });
    pluginManager->on("controller:volumetric-measurement:active:change", [=](Event const &event) {
        double newWeight = event.getFloat("value");
        if (round(newWeight * 10.0) != round(activeWeight * 10.0)) {
            activeWeight = newWeight;
            rerender = true;
        }
    });
    // Task names cap at 15 chars; "DefaultUI::loopProfiles" read as "DefaultUI::loop" in panics. SD + JSON need the headroom.
    xTaskCreatePinnedToCore(profileLoopTask, "UI::profiles", configMINIMAL_STACK_SIZE * 6, this, 1, &profileTaskHandle, 0);
}

// True while any pointer input device (the touch panel) is pressed.
static bool pointerPressed() {
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER && indev->proc.state == LV_INDEV_STATE_PRESSED)
            return true;
    }
    return false;
}

void DefaultUI::loop() {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
    const unsigned long now = ::millis();
    if (touchFlushHeld) {
        if (!controller->isActive()) {
            touchFlushHeld = false;
        } else if (!pointerPressed()) {
            touchFlushHeld = false;
            controller->onFlushRelease();
        }
    }
    if (portraitReady &&
        (rerender || now - lastRender > (controller->isActive() ? RERENDER_INTERVAL_ACTIVE : RERENDER_INTERVAL_IDLE))) {
        rerender = false;
        lastRender = now;
        if (controller->isErrorState())
            changeScreen(SCREEN_ID_STANDBY_SCREEN);
        // Portrait view bypasses generated EEZ screens; only refresh the live process/chart data it consumes.
        updateBrewProcess();
        updateShotChart();
        renderPortraitUI();
    }
    lv_task_handler();
    return;
#else
    const unsigned long now = ::millis();
    const unsigned long diff = now - lastRender;

    if (touchFlushHeld) {
        if (!controller->isActive()) {
            touchFlushHeld = false;
        } else if (!pointerPressed()) {
            touchFlushHeld = false;
            controller->onFlushRelease();
        }
    }

    if (now - lastTempLog > TEMP_HISTORY_INTERVAL) {
        lastTempLog = now;
        if (++heatingFlashTick % 4 == 0) {
            heatingFlash = !heatingFlash;
            rerender = true;
        }
    }

    if ((controller->isActive() && diff > RERENDER_INTERVAL_ACTIVE) || diff > RERENDER_INTERVAL_IDLE) {
        rerender = true;
    }

    if (rerender) {
        rerender = false;
        lastRender = now;
        applyTheme();
        if (controller->isErrorState()) {
            changeScreen(SCREEN_ID_STANDBY_SCREEN);
        }
        updateState();
        // Fill the EEZ data models before handleScreenChange() creates/ticks a screen (undefined fields abort the flow).
        updateSystemStatus();
        updateWarnings();
        updateProfileInfo();
        updateBoiler();
        updateBrewProcess();
        updateShotChart();
        const auto dosing = SmartDose.getUIState();
        eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SET_DOSE_STATE, IntegerValue(dosing.state));
        eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SET_DOSE_AVAILABLE, BooleanValue(dosing.available));
        currentWeight = FloatValue(currentScreen == SCREEN_ID_BREW_SCREEN && dosing.state != 0 ? dosing.weight : activeWeight);
        eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SCALE_WEIGHT_CURRENT, currentWeight);

        char timeBuf[12];
        formatDuration(controller->getSettings().getTargetGrindDuration(), timeBuf, sizeof(timeBuf));
        if (stringChanged(grindTimeTarget.getString(), timeBuf)) {
            grindTimeTarget = StringValue(timeBuf);
            eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_GRIND_TIME_TARGET, grindTimeTarget);
        }
        grindWeightTarget = FloatValue(controller->getSettings().getTargetGrindVolume());
        eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_GRIND_WEIGHT_TARGET, grindWeightTarget);

        handleScreenChange();
        currentScreen = static_cast<ScreensEnum>(eez_flow_get_current_screen());
        updateProfilePreview();
        effect_mgr.evaluate_all();

        if (currentScreen == SCREEN_ID_STANDBY_SCREEN) {
            if (standbyEnterTime > 0) {
                const Settings &settings = controller->getSettings();
                const unsigned long now = millis();
                if (now - standbyEnterTime >= settings.getStandbyBrightnessTimeout()) {
                    setBrightness(settings.getStandbyBrightness());
                }
            }
        }
    }

    ui_tick();
    // EEZ owns visibility. Pulse only the selected Automagic icon while not ready.
    // Restore every other icon so a state change cannot leave it dimmed.
    static uint32_t lastDoseBlinkUpdate = 0;
    if (currentScreen == SCREEN_ID_BREW_SCREEN && millis() - lastDoseBlinkUpdate >= 100u) {
        lastDoseBlinkUpdate = millis();
        const auto dosing = SmartDose.getUIState();
        lv_obj_t *const icons[] = {objects.smart_dose_cup, objects.smart_dose_manual, objects.smart_dose_portafilter};
        for (int i = 0; i < 3; ++i) {
            lv_obj_t *icon = icons[i];
            if (icon == nullptr)
                continue;
            const lv_opa_t opacity = dosing.state == i + 1 && dosing.blinking && (millis() / 400u) % 2u ? 64 : LV_OPA_COVER;
            if (lv_obj_get_style_img_opa(icon, LV_PART_MAIN) != opacity)
                lv_obj_set_style_img_opa(icon, opacity, LV_PART_MAIN | LV_STATE_DEFAULT);
        }
    }
    lv_task_handler();
#endif
}

void DefaultUI::loopProfiles() {
    if (!profileLoaded) {
        // Build into locals and swap under the lock — the UI task reads these concurrently (GM-147).
        const auto favoritedIds = profileManager->getFavoritedProfiles();
        std::vector<String> ids;
        ids.reserve(favoritedIds.size() + 1);
        ids.emplace_back(controller->getSettings().getSelectedProfile());
        for (const auto &id : favoritedIds) {
            if (std::find(ids.begin(), ids.end(), id) == ids.end())
                ids.emplace_back(id);
        }
        std::vector<Profile> profiles;
        std::vector<bool> hasImage;
        std::vector<String> validIds;
        profiles.reserve(ids.size());
        hasImage.reserve(ids.size());
        validIds.reserve(ids.size());
        const std::vector<String> imageIds = controller->isSDCard() ? profileManager->listProfileImages() : std::vector<String>{};
        for (const auto &profileId : ids) {
            Profile profile{};
            if (!profileManager->loadProfile(profileId, profile)) {
                ESP_LOGW("DefaultUI", "Skipping unreadable profile %s", profileId.c_str());
                continue;
            }
            profiles.emplace_back(std::move(profile));
            validIds.emplace_back(profileId);
            hasImage.push_back(std::find(imageIds.begin(), imageIds.end(), profileId) != imageIds.end());
        }
        {
            std::lock_guard<std::mutex> guard(profilesMutex);
            favoritedProfileIds = std::move(validIds);
            favoritedProfiles = std::move(profiles);
            favoritedHasImage = std::move(hasImage);
            const int count = static_cast<int>(favoritedProfileIds.size());
            currentProfileIdx = count == 0 ? 0 : std::min(currentProfileIdx, count - 1);
            profilesGeneration++;
        }
        profileLoaded = 1;
    }
    loadRequestedImage();
}

// SD reads stay on this task: a slow or failing card must not block rendering or overflow the UI task's stack.
void DefaultUI::loadRequestedImage() {
    String wanted;
    int request;
    {
        std::lock_guard<std::mutex> guard(imageMutex);
        wanted = imageWantedId;
        request = imageRequest;
    }
    const int generation = imageGeneration;
    if (wanted.isEmpty() || (request == imageLoadedRequest && generation == imageLoadedGeneration))
        return;
    uint8_t *pixels = profileManager->loadProfileImage(wanted);
    imageLoadedRequest = request;
    imageLoadedGeneration = generation;
    if (pixels == nullptr)
        return;
    {
        std::lock_guard<std::mutex> guard(imageMutex);
        free(imagePending);
        imagePending = pixels;
        imagePendingId = wanted;
    }
    rerender = true;
}

ScreensEnum DefaultUI::screenForMode(int mode) {
    switch (mode) {
    case MODE_BREW:
        return SCREEN_ID_BREW_SCREEN;
    case MODE_GRIND:
        return SCREEN_ID_GRIND_SCREEN;
    case MODE_STEAM:
        return SCREEN_ID_STEAM_SCREEN;
    case MODE_WATER:
        return SCREEN_ID_WATER_SCREEN;
    default:
        return SCREEN_ID_STANDBY_SCREEN;
    }
}

void DefaultUI::onWelcomeContinue() {
    welcomeActive = false;
    changeScreen(screenForMode(mode));
}

void DefaultUI::changeScreen(ScreensEnum screen) {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
    currentScreen = targetScreen = screen;
    portraitMenuOpen = false;
    portraitModesOpen = false;
    portraitWifiOpen = false;
    portraitProfilePicker = screen == SCREEN_ID_NEW_PROFILE_SCREEN;
    rerender = true;
    return;
#else
    targetScreen = welcomeActive ? SCREEN_ID_WELCOME_SCREEN : screen;
    brewScreenState = BrewScreenState::Brew;
    rerender = true;
    // Reset some submenus
#endif
}

void DefaultUI::changeBrewScreenMode(BrewScreenState state) {
    brewScreenState = state;
    rerender = true;
}

void DefaultUI::onProfileSwitch() {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
    currentProfileIdx = 0;
    portraitWifiOpen = false;
    portraitMenuOpen = false;
    portraitModesOpen = false;
    portraitProfilePicker = true;
    rerender = true;
    return;
#endif
    currentProfileIdx = 0;
    profileDetailsVisible = false;
    changeScreen(SCREEN_ID_NEW_PROFILE_SCREEN);
}

void DefaultUI::onNextProfile() {
    std::lock_guard<std::mutex> guard(profilesMutex);
    if (currentProfileIdx + 1 < static_cast<int>(favoritedProfileIds.size())) {
        currentProfileIdx++;
        profileDetailsVisible = false;
    }
    rerender = true;
}

void DefaultUI::onPreviousProfile() {
    if (currentProfileIdx > 0) {
        currentProfileIdx--;
        profileDetailsVisible = false;
    }
    rerender = true;
}

void DefaultUI::onProfileDetailToggle() {
    profileDetailsVisible = !profileDetailsVisible;
    rerender = true;
}

void DefaultUI::onProfileSelect() {
    String id;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        if (currentProfileIdx >= 0 && currentProfileIdx < static_cast<int>(favoritedProfileIds.size())) {
            id = favoritedProfileIds[currentProfileIdx];
        }
    }
    if (id.isEmpty() || !profileManager->selectProfile(id)) {
        reloadProfiles();
        return;
    }
    profileDirty = false;
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
    portraitProfilePicker = false;
#endif
    changeScreen(SCREEN_ID_BREW_SCREEN);
}

void DefaultUI::onVolumetricDelete() {
    controller->onVolumetricDelete();
    profileDirty = true;
}

void DefaultUI::setupPanel() {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
    buildPortraitUI();
    lv_scr_load(portraitScreen);
    lv_task_handler();
    delay(100);
    setBrightness(controller->getSettings().getMainBrightness());
    return;
#else
    ui_init();
    gaugeSetpointsInside = controller->areGaugeSetpointsInside();
    applyGaugeSetpointStyle(gaugeSetpointsInside);
    setupState();
    applyTheme();
    // First run boots straight into the welcome screen; it stays until the setup wizard finishes or is skipped
    welcomeActive = !controller->getSettings().isSetupDone();
    if (welcomeActive) {
        eez_flow_set_screen(SCREEN_ID_WELCOME_SCREEN, LV_SCR_LOAD_ANIM_NONE, 0, 0);
        currentScreen = targetScreen = SCREEN_ID_WELCOME_SCREEN;
    }
    ui_tick();

    lv_obj_t *startScreen = lv_scr_act();
    lv_obj_t *black = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(black, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(black, LV_OPA_COVER, LV_PART_MAIN);
    lv_scr_load(black);
    lv_scr_load_anim(startScreen, LV_SCR_LOAD_ANIM_FADE_ON, STARTUP_FADE_MS, 0, true);

    lv_task_handler();

    delay(100);
    // Set initial brightness based on settings
    const ::Settings &settings = controller->getSettings();
    setBrightness(settings.getMainBrightness());
#endif
}


#ifdef GAGGIMATE_WAVESHARE_164_V1_1
void DefaultUI::buildPortraitUI() {
    const lv_color_t background = lv_color_hex(0x050607);
    const lv_color_t panel = lv_color_hex(0x101317);
    const lv_color_t muted = lv_color_hex(0x838A92);
    const lv_color_t white = lv_color_hex(0xF5F6F7);
    const lv_color_t red = lv_color_hex(0xE85B55);
    const lv_color_t green = lv_color_hex(0x53D9A0);
    const lv_color_t accent = lv_color_hex(0x293742);

    portraitScreen = lv_obj_create(nullptr);
    lv_obj_clear_flag(portraitScreen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(portraitScreen, background, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(portraitScreen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(portraitScreen, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(portraitScreen, 0, LV_PART_MAIN);

    // The content viewport scrolls vertically; the four navigation controls stay fixed.
    portraitMainPanel = lv_obj_create(portraitScreen);
    lv_obj_set_pos(portraitMainPanel, 0, 0);
    lv_obj_set_size(portraitMainPanel, 280, 404);
    lv_obj_add_flag(portraitMainPanel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(portraitMainPanel, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(portraitMainPanel, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(portraitMainPanel, background, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(portraitMainPanel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(portraitMainPanel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(portraitMainPanel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(portraitMainPanel, 0, LV_PART_MAIN);

    portraitStatusLabel = portraitLabel(portraitMainPanel, "GAGGIMATE  •  WAITING FOR MACHINE",
                                        12, 6, 256, 18, &lv_font_montserrat_14, muted,
                                        LV_TEXT_ALIGN_CENTER);
    portraitPhaseLabel = portraitLabel(portraitMainPanel, "READY TO BREW", 12, 31, 256, 25,
                                       &lv_font_montserrat_20, white, LV_TEXT_ALIGN_CENTER);
    portraitTimerLabel = portraitLabel(portraitMainPanel, "0:00", 12, 56, 256, 47,
                                       &lv_font_montserrat_34, white, LV_TEXT_ALIGN_CENTER);

    portraitTempLabel = portraitLabel(portraitMainPanel, "--°C", 22, 111, 108, 28,
                                      &lv_font_montserrat_18, red, LV_TEXT_ALIGN_CENTER);
    portraitFlowLabel = portraitLabel(portraitMainPanel, "--.- ml/s", 150, 111, 108, 28,
                                      &lv_font_montserrat_18, green, LV_TEXT_ALIGN_CENTER);

    portraitScaleStatusLabel = portraitLabel(portraitMainPanel, "SCALE NOT CONNECTED",
                                              12, 145, 118, 18, &lv_font_montserrat_14, muted);
    portraitWeightLabel = portraitLabel(portraitMainPanel, "--.- g", 126, 137, 142, 31,
                                        &lv_font_montserrat_24, white, LV_TEXT_ALIGN_RIGHT);

    portraitShotChart = lv_chart_create(portraitMainPanel);
    lv_obj_set_pos(portraitShotChart, 12, 176);
    lv_obj_set_size(portraitShotChart, 256, 96);
    lv_obj_add_flag(portraitShotChart, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(portraitShotChart, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(portraitShotChart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_opa(portraitShotChart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_line_width(portraitShotChart, 0, LV_PART_MAIN);
    styleTrendChart(portraitShotChart, SHOT_CHART_POINTS);
    shotChart = portraitShotChart;
    for (int i = 0; i < SHOT_SERIES_COUNT; i++) {
        shotSeries[i] = lv_chart_add_series(portraitShotChart, lv_color_hex(0), LV_CHART_AXIS_PRIMARY_Y);
        lv_chart_set_ext_y_array(portraitShotChart, shotSeries[i], shotPoints[i]);
    }
    lv_obj_add_event_cb(portraitShotChart, shotChartDrawCb, LV_EVENT_DRAW_PART_BEGIN, this);
    lv_obj_add_event_cb(portraitShotChart, shotChartDrawCb, LV_EVENT_DRAW_PART_END, this);
    lv_obj_add_event_cb(portraitShotChart, shotChartBackgroundCb, LV_EVENT_DRAW_MAIN_BEGIN, this);
    applyShotChartTheme();

    portraitProgressLabel = portraitLabel(portraitMainPanel, "PROFILE TARGET  •  0.0 / 0.0 g",
                                           12, 178, 256, 20, &lv_font_montserrat_14, muted,
                                           LV_TEXT_ALIGN_CENTER);
    portraitProfileNameLabel = portraitLabel(portraitMainPanel, "Loading profile...", 12, 202, 256, 24,
                                              &lv_font_montserrat_18, white, LV_TEXT_ALIGN_CENTER);
    portraitProfileDetailsLabel = portraitLabel(portraitMainPanel, "", 12, 226, 256, 18,
                                                 &lv_font_montserrat_14, muted, LV_TEXT_ALIGN_CENTER);

    portraitActionButton = portraitButton(portraitMainPanel, LV_SYMBOL_PLAY "  PLAY", 14, 252, 252, 48,
                                          accent, nullptr, this, 20);
    portraitActionButtonLabel = lv_obj_get_child(portraitActionButton, 0);
    portraitActionHintLabel = portraitLabel(portraitMainPanel, "HOLD TO FLUSH  •  RELEASE TO STOP",
                                              12, 302, 256, 18, &lv_font_montserrat_14,
                                              lv_color_hex(0x838A92), LV_TEXT_ALIGN_CENTER);
    lv_obj_add_event_cb(portraitActionButton, portraitActionPressedEvent, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(portraitActionButton, portraitActionLongPressedEvent, LV_EVENT_LONG_PRESSED, this);
    lv_obj_add_event_cb(portraitActionButton, portraitActionReleasedEvent, LV_EVENT_RELEASED, this);

    portraitTargetTempLabel = portraitLabel(portraitMainPanel, "TARGET TEMP  --°C", 14, 326, 150, 24,
                                             &lv_font_montserrat_14, white);
    portraitTempDownButton = portraitButton(portraitMainPanel, "−", 174, 318, 42, 40, panel,
                                             portraitTempLowerEvent, this, 20);
    portraitTempUpButton = portraitButton(portraitMainPanel, "+", 222, 318, 42, 40, panel,
                                           portraitTempRaiseEvent, this, 20);

    portraitTargetVolumeLabel = portraitLabel(portraitMainPanel, "BREW TARGET", 14, 376, 136, 22,
                                               &lv_font_montserrat_14, muted);
    portraitTargetDownButton = portraitButton(portraitMainPanel, "−", 150, 368, 42, 40, panel,
                                               portraitTargetLowerEvent, this, 20);
    portraitTargetUpButton = portraitButton(portraitMainPanel, "+", 198, 368, 42, 40, panel,
                                             portraitTargetRaiseEvent, this, 20);
    portraitTareButton = portraitButton(portraitMainPanel, "TARE SCALE", 14, 424, 252, 40, panel,
                                        portraitTareEvent, this, 16);

    portraitPickerPanel = lv_obj_create(portraitScreen);
    lv_obj_set_pos(portraitPickerPanel, 10, 22);
    lv_obj_set_size(portraitPickerPanel, 260, 370);
    lv_obj_clear_flag(portraitPickerPanel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(portraitPickerPanel, panel, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(portraitPickerPanel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(portraitPickerPanel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(portraitPickerPanel, 18, LV_PART_MAIN);
    portraitLabel(portraitPickerPanel, "CHOOSE PROFILE", 14, 18, 232, 22,
                  &lv_font_montserrat_16, muted, LV_TEXT_ALIGN_CENTER);
    portraitPickerNameLabel = portraitLabel(portraitPickerPanel, "Loading...", 14, 80, 232, 56,
                                             &lv_font_montserrat_20, white, LV_TEXT_ALIGN_CENTER);
    portraitPickerDetailsLabel = portraitLabel(portraitPickerPanel, "", 14, 143, 232, 28,
                                                &lv_font_montserrat_14, green, LV_TEXT_ALIGN_CENTER);
    portraitButton(portraitPickerPanel, "PREVIOUS", 14, 205, 108, 42, background,
                   portraitProfilePreviousEvent, this, 16);
    portraitButton(portraitPickerPanel, "NEXT", 138, 205, 108, 42, background,
                   portraitProfileNextEvent, this, 16);
    portraitButton(portraitPickerPanel, "USE PROFILE", 14, 266, 232, 44, accent,
                   portraitProfileSelectEvent, this, 16);
    portraitButton(portraitPickerPanel, "BACK", 14, 324, 232, 32, background,
                   portraitProfileBackEvent, this, 14);
    lv_obj_add_flag(portraitPickerPanel, LV_OBJ_FLAG_HIDDEN);

    portraitMenuPanel = lv_obj_create(portraitScreen);
    lv_obj_set_pos(portraitMenuPanel, 10, 22);
    lv_obj_set_size(portraitMenuPanel, 260, 380);
    lv_obj_add_flag(portraitMenuPanel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(portraitMenuPanel, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(portraitMenuPanel, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_color(portraitMenuPanel, panel, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(portraitMenuPanel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(portraitMenuPanel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(portraitMenuPanel, 18, LV_PART_MAIN);
    portraitMenuTitleLabel = portraitLabel(portraitMenuPanel, "MODES & MENU", 12, 12, 236, 24,
                                            &lv_font_montserrat_18, white, LV_TEXT_ALIGN_CENTER);
    portraitMenuInfoLabel = portraitLabel(portraitMenuPanel, "Choose a mode or return to brewing.",
                                           14, 42, 232, 32, &lv_font_montserrat_14, muted,
                                           LV_TEXT_ALIGN_CENTER);
    portraitButton(portraitMenuPanel, "BREW", 14, 84, 232, 42, background,
                   portraitModeBrewEvent, this, 16);
    portraitButton(portraitMenuPanel, "STEAM", 14, 136, 232, 42, background,
                   portraitModeSteamEvent, this, 16);
    portraitButton(portraitMenuPanel, "HOT WATER", 14, 188, 232, 42, background,
                   portraitModeWaterEvent, this, 16);
    portraitButton(portraitMenuPanel, "GRIND", 14, 240, 232, 42, background,
                   portraitModeGrindEvent, this, 16);
    portraitButton(portraitMenuPanel, "WI-FI SETUP", 14, 292, 110, 42, background,
                    portraitMenuWifiEvent, this, 14);
    portraitButton(portraitMenuPanel, "DEVICE INFO", 136, 292, 110, 42, background,
                    portraitMenuInfoEvent, this, 14);
    portraitButton(portraitMenuPanel, "STANDBY", 14, 344, 110, 36, background,
                    portraitMenuStandbyEvent, this, 14);
    portraitButton(portraitMenuPanel, "BACK", 136, 344, 110, 36, accent,
                    portraitMenuBackEvent, this, 14);
    lv_obj_add_flag(portraitMenuPanel, LV_OBJ_FLAG_HIDDEN);

    portraitWifiPanel = lv_obj_create(portraitScreen);
    lv_obj_set_pos(portraitWifiPanel, 10, 22);
    lv_obj_set_size(portraitWifiPanel, 260, 380);
    lv_obj_clear_flag(portraitWifiPanel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(portraitWifiPanel, panel, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(portraitWifiPanel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(portraitWifiPanel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(portraitWifiPanel, 18, LV_PART_MAIN);
    portraitLabel(portraitWifiPanel, "WI-FI SETUP", 12, 12, 236, 24,
                  &lv_font_montserrat_18, white, LV_TEXT_ALIGN_CENTER);
    portraitWifiInfoLabel = portraitLabel(portraitWifiPanel, "Scan to join GaggiMate setup Wi-Fi.",
                                           14, 42, 232, 38, &lv_font_montserrat_14, muted,
                                           LV_TEXT_ALIGN_CENTER);
    portraitWifiQr = lv_qrcode_create(portraitWifiPanel, 128, lv_color_black(), lv_color_white());
    lv_obj_set_pos(portraitWifiQr, 66, 86);
    lv_obj_set_size(portraitWifiQr, 128, 128);
    lv_qrcode_update(portraitWifiQr, "WIFI:S:GaggiMate;;;;", 20);
    lv_obj_add_flag(portraitWifiQr, LV_OBJ_FLAG_HIDDEN);
    portraitWifiNetworkLabel = portraitLabel(portraitWifiPanel, "NETWORK: GaggiMate", 12, 220, 236, 20,
                                              &lv_font_montserrat_14, white, LV_TEXT_ALIGN_CENTER);
    portraitWifiPasswordLabel = portraitLabel(portraitWifiPanel, "", 12, 244, 236, 20,
                                               &lv_font_montserrat_14, green, LV_TEXT_ALIGN_CENTER);
    portraitButton(portraitWifiPanel, "BACK", 14, 336, 232, 36, accent,
                   portraitWifiBackEvent, this, 14);
    lv_obj_add_flag(portraitWifiPanel, LV_OBJ_FLAG_HIDDEN);

    // Fixed navigation remains visible while the main content scrolls.
    portraitButton(portraitScreen, "BREW", 4, 412, 65, 40, panel,
                   portraitNavBrewEvent, this, 14);
    portraitButton(portraitScreen, "MODES", 71, 412, 65, 40, panel,
                   portraitNavModesEvent, this, 14);
    portraitButton(portraitScreen, "PROFILES", 138, 412, 65, 40, panel,
                   portraitNavProfilesEvent, this, 14);
    portraitButton(portraitScreen, "MENU", 205, 412, 71, 40, panel,
                   portraitNavMenuEvent, this, 14);

    portraitReady = false;
}

void DefaultUI::renderPortraitUI() {
    if (!portraitReady || portraitScreen == nullptr)
        return;

    const bool active = controller->isBrewActive();
    const bool processActive = controller->isActive();
    const bool connected = controller->getClientController()->isConnected();
    const bool wifi = WiFi.status() == WL_CONNECTED;
    String status = connected ? "GAGGIMATE  •  MACHINE CONNECTED" : "GAGGIMATE  •  WAITING FOR MACHINE";
    if (wifi)
        status += "  •  WIFI";
    lv_label_set_text(portraitStatusLabel, status.c_str());

    const bool scaleConnected = controller->isScaleSourceHealthy(controller->getEffectiveScaleSource());
    String scaleStatus = scaleConnected ? controller->getActiveScaleSourceName() : "SCALE NOT CONNECTED";
    lv_label_set_text(portraitScaleStatusLabel, scaleStatus.c_str());
    lv_obj_set_style_text_color(portraitScaleStatusLabel, scaleConnected ? lv_color_hex(0x53D9A0) : lv_color_hex(0x838A92),
                                LV_PART_MAIN);
    if (scaleConnected)
        lv_label_set_text_fmt(portraitWeightLabel, "%.1f g", activeWeight);
    else
        lv_label_set_text(portraitWeightLabel, "--.- g");

    const float displayTemp = currentScreen == SCREEN_ID_STEAM_SCREEN && dualBoiler
                                  ? controller->getCurrentSteamTemp()
                                  : controller->getCurrentTemp();
    lv_label_set_text_fmt(portraitTempLabel, "%.0f°C", displayTemp);
    lv_label_set_text_fmt(portraitFlowLabel, "%.1f ml/s", controller->getCurrentPumpFlow());

    const Profile &selected = profileManager->getSelectedProfile();
    const char *phase = "READY TO BREW";
    if (currentScreen == SCREEN_ID_STATUS_SCREEN && active && brewProcess.phase_name() != nullptr &&
        brewProcess.phase_name()[0] != '\0')
        phase = brewProcess.phase_name();
    else if (currentScreen == SCREEN_ID_STANDBY_SCREEN)
        phase = "STANDBY";
    else if (currentScreen == SCREEN_ID_STEAM_SCREEN)
        phase = "STEAM";
    else if (currentScreen == SCREEN_ID_WATER_SCREEN)
        phase = "HOT WATER";
    else if (currentScreen == SCREEN_ID_GRIND_SCREEN)
        phase = "GRIND";
    lv_label_set_text(portraitPhaseLabel, phase);

    char totalTime[12];
    formatDuration(static_cast<unsigned long>(selected.getTotalDuration() * 1000.0f), totalTime, sizeof(totalTime));
    const char *elapsed = active && brewProcess.elapsed_time() != nullptr ? brewProcess.elapsed_time() : "0:00";
    lv_label_set_text(portraitTimerLabel, currentScreen == SCREEN_ID_STATUS_SCREEN ? elapsed : totalTime);

    if (active && currentScreen == SCREEN_ID_STATUS_SCREEN) {
        if (brewProcess.phase_value_is_weight()) {
            lv_label_set_text_fmt(portraitProgressLabel, "%.1f / %.1f g  •  %.0f%%",
                                  brewProcess.phase_value_current(), brewProcess.phase_value_target(),
                                  brewProcess.elapsed_percentage());
        } else {
            lv_label_set_text_fmt(portraitProgressLabel, "%.1f / %.1f s  •  %.0f%%",
                                  brewProcess.phase_value_current(), brewProcess.phase_value_target(),
                                  brewProcess.elapsed_percentage());
        }
    } else {
        lv_label_set_text_fmt(portraitProgressLabel, "TARGET  %.0f g  •  PROFILE  %s",
                              selected.getTotalVolume(), totalTime);
    }

    lv_label_set_text(portraitProfileNameLabel, selected.label.c_str());
    lv_label_set_text_fmt(portraitProfileDetailsLabel, "%.0f°C  •  %lu s  •  %.0f g",
                          selected.temperature, static_cast<unsigned long>(selected.getTotalDuration()),
                          selected.getTotalVolume());
    const float targetTemperature = currentScreen == SCREEN_ID_STEAM_SCREEN && dualBoiler
                                        ? controller->getTargetSteamTemp()
                                        : controller->getTargetTemp();
    lv_label_set_text_fmt(portraitTargetTempLabel, "TARGET TEMP  %.0f°C", targetTemperature);

    const bool showShotChart = active && currentScreen == SCREEN_ID_STATUS_SCREEN;
    const lv_coord_t contentY = showShotChart ? 277 : 178;
    lv_obj_set_pos(portraitProgressLabel, 12, contentY);
    lv_obj_set_pos(portraitProfileNameLabel, 12, contentY + 24);
    lv_obj_set_pos(portraitProfileDetailsLabel, 12, contentY + 48);
    lv_obj_set_pos(portraitActionButton, 14, contentY + 74);
    lv_obj_set_pos(portraitActionHintLabel, 12, contentY + 123);
    lv_obj_set_pos(portraitTargetTempLabel, 14, contentY + 148);
    lv_obj_set_pos(portraitTempDownButton, 174, contentY + 140);
    lv_obj_set_pos(portraitTempUpButton, 222, contentY + 140);
    lv_obj_set_pos(portraitTargetVolumeLabel, 14, contentY + 198);
    lv_obj_set_pos(portraitTargetDownButton, 150, contentY + 190);
    lv_obj_set_pos(portraitTargetUpButton, 198, contentY + 190);
    lv_obj_set_pos(portraitTareButton, 14, contentY + 246);

    if (showShotChart) {
        lv_obj_clear_flag(portraitShotChart, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(portraitPhaseLabel, lv_color_hex(0xF5F6F7), LV_PART_MAIN);
        lv_label_set_text(portraitActionButtonLabel, LV_SYMBOL_STOP "  STOP SHOT");
    } else {
        lv_obj_add_flag(portraitShotChart, LV_OBJ_FLAG_HIDDEN);
        if (currentScreen == SCREEN_ID_STANDBY_SCREEN)
            lv_label_set_text(portraitActionButtonLabel, LV_SYMBOL_PLAY "  WAKE / BREW");
        else if (currentScreen == SCREEN_ID_STEAM_SCREEN) {
            if (controller->isSteamControlsAvailable())
                lv_label_set_text(portraitActionButtonLabel, controller->isSteamHeaterActive() ? "STOP STEAM" : "STEAM OFF");
            else
                lv_label_set_text(portraitActionButtonLabel, processActive ? LV_SYMBOL_STOP "  STOP STEAM" : "STEAM OFF");
        } else if (currentScreen == SCREEN_ID_WATER_SCREEN)
            lv_label_set_text(portraitActionButtonLabel, controller->isWaterValveActive() ? "STOP WATER" : "START WATER");
        else if (currentScreen == SCREEN_ID_GRIND_SCREEN)
            lv_label_set_text(portraitActionButtonLabel, controller->isGrindActive() ? "STOP GRIND" : "START GRIND");
        else
            lv_label_set_text(portraitActionButtonLabel, LV_SYMBOL_PLAY "  PLAY");
    }

    const bool showBrewControls = !processActive && currentScreen != SCREEN_ID_STANDBY_SCREEN;
    if (showBrewControls) {
        lv_obj_clear_flag(portraitTargetTempLabel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitTempDownButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitTempUpButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitTargetDownButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitTargetUpButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitTareButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitActionHintLabel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(portraitTargetTempLabel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitTempDownButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitTempUpButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitTargetDownButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitTargetUpButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitTareButton, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitActionHintLabel, LV_OBJ_FLAG_HIDDEN);
    }

    if (portraitProfilePicker) {
        lv_obj_add_flag(portraitMainPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitPickerPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitMenuPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitWifiPanel, LV_OBJ_FLAG_HIDDEN);
        String name = "No favorite profiles";
        String details = "Add favorites in the web UI";
        {
            std::lock_guard<std::mutex> guard(profilesMutex);
            if (!favoritedProfiles.empty() && currentProfileIdx >= 0 &&
                currentProfileIdx < static_cast<int>(favoritedProfiles.size())) {
                const Profile &preview = favoritedProfiles[currentProfileIdx];
                name = preview.label;
                char detailBuf[80];
                snprintf(detailBuf, sizeof(detailBuf), "%.0f°C  •  %lu s  •  %.0f g", preview.temperature,
                         static_cast<unsigned long>(preview.getTotalDuration()), preview.getTotalVolume());
                details = detailBuf;
            }
        }
        lv_label_set_text(portraitPickerNameLabel, name.c_str());
        lv_label_set_text(portraitPickerDetailsLabel, details.c_str());
    } else if (portraitWifiOpen) {
        lv_obj_add_flag(portraitMainPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitPickerPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitMenuPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitWifiPanel, LV_OBJ_FLAG_HIDDEN);
        const wifi_mode_t wifiMode = WiFi.getMode();
        apActive = wifiMode == WIFI_MODE_AP || wifiMode == WIFI_MODE_APSTA;
        wifiConnected = WiFi.status() == WL_CONNECTED;
        if (apActive || wifiConnected)
            lv_obj_clear_flag(portraitWifiQr, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(portraitWifiQr, LV_OBJ_FLAG_HIDDEN);
        if (apActive) {
            lv_label_set_text(portraitWifiInfoLabel, "Scan to join GaggiMate Wi-Fi.\nThen open http://4.4.4.1/");
            lv_label_set_text(portraitWifiNetworkLabel, "NETWORK: GaggiMate");
            const String password = "PASSWORD: " + controller->getSettings().getWifiApPassword();
            lv_label_set_text(portraitWifiPasswordLabel, password.c_str());
        } else if (wifiConnected) {
            lv_label_set_text(portraitWifiInfoLabel, "Scan to open the GaggiMate web interface.\nUse the address below.");
            const String network = "CONNECTED: " + controller->getSettings().getWifiSsid();
            lv_label_set_text(portraitWifiNetworkLabel, network.c_str());
            const String address = "WEB: http://" + WiFi.localIP().toString() + "/";
            lv_label_set_text(portraitWifiPasswordLabel, address.c_str());
        } else {
            lv_label_set_text(portraitWifiInfoLabel, "No Wi-Fi access point is active.\nRestart the display to start setup.");
            lv_label_set_text(portraitWifiNetworkLabel, "NETWORK: disconnected");
            lv_label_set_text(portraitWifiPasswordLabel, "");
        }
    } else if (portraitMenuOpen) {
        lv_obj_add_flag(portraitMainPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitPickerPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitWifiPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(portraitMenuPanel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(portraitMainPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitPickerPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitMenuPanel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(portraitWifiPanel, LV_OBJ_FLAG_HIDDEN);
    }
}

void DefaultUI::portraitStartStopEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    if (self->currentScreen == SCREEN_ID_STANDBY_SCREEN) {
        self->controller->deactivate();
        self->controller->setMode(MODE_BREW);
        self->changeScreen(SCREEN_ID_BREW_SCREEN);
    } else if (self->currentScreen == SCREEN_ID_STATUS_SCREEN && self->controller->isBrewActive()) {
        self->controller->deactivate();
        self->controller->clear();
    } else if (self->currentScreen == SCREEN_ID_STEAM_SCREEN) {
        if (self->controller->isSteamControlsAvailable())
            self->controller->toggleSteamHeater();
        else if (self->controller->isActive())
            self->controller->deactivate();
    } else if (self->currentScreen == SCREEN_ID_WATER_SCREEN) {
        if (self->controller->getSystemInfo().capabilities.dualBoiler)
            self->controller->toggleWaterValve();
        else
            self->controller->isActive() ? self->controller->deactivate() : self->controller->activate();
    } else if (self->currentScreen == SCREEN_ID_GRIND_SCREEN) {
        self->controller->isGrindActive() ? self->controller->deactivateGrind() : self->controller->activateGrind();
    } else {
        if (self->controller->getMode() != MODE_BREW)
            self->controller->setMode(MODE_BREW);
        self->controller->activate();
    }
    self->rerender = true;
}

void DefaultUI::portraitProfileOpenEvent(lv_event_t *e) {
    static_cast<DefaultUI *>(lv_event_get_user_data(e))->onProfileSwitch();
}
void DefaultUI::portraitProfilePreviousEvent(lv_event_t *e) {
    static_cast<DefaultUI *>(lv_event_get_user_data(e))->onPreviousProfile();
}
void DefaultUI::portraitProfileNextEvent(lv_event_t *e) {
    static_cast<DefaultUI *>(lv_event_get_user_data(e))->onNextProfile();
}
void DefaultUI::portraitProfileSelectEvent(lv_event_t *e) {
    static_cast<DefaultUI *>(lv_event_get_user_data(e))->onProfileSelect();
}
void DefaultUI::portraitProfileBackEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->portraitProfilePicker = false;
    self->rerender = true;
}
void DefaultUI::portraitTempLowerEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->markProfileDirty();
    if (self->currentScreen == SCREEN_ID_STEAM_SCREEN && self->controller->isSteamControlsAvailable())
        self->controller->lowerSteamTemp();
    else
        self->controller->lowerTemp();
    self->rerender = true;
}
void DefaultUI::portraitTempRaiseEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->markProfileDirty();
    if (self->currentScreen == SCREEN_ID_STEAM_SCREEN && self->controller->isSteamControlsAvailable())
        self->controller->raiseSteamTemp();
    else
        self->controller->raiseTemp();
    self->rerender = true;
}
void DefaultUI::portraitTargetLowerEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    if (self->currentScreen == SCREEN_ID_GRIND_SCREEN)
        self->controller->lowerGrindTarget();
    else
        self->controller->lowerBrewTarget();
    self->rerender = true;
}
void DefaultUI::portraitTargetRaiseEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    if (self->currentScreen == SCREEN_ID_GRIND_SCREEN)
        self->controller->raiseGrindTarget();
    else
        self->controller->raiseBrewTarget();
    self->rerender = true;
}
void DefaultUI::portraitTareEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    SmartDose.onTare(true);
    SmartDose.onTare(false);
    self->controller->getClientController()->tare();
    self->controller->getClientController()->tareHardwareScale();
    BLEScales.tare();
    self->rerender = true;
}
void DefaultUI::portraitNavBrewEvent(lv_event_t *e) {
    portraitModeBrewEvent(e);
}
void DefaultUI::portraitNavModesEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->portraitWifiOpen = false;
    self->portraitMenuOpen = true;
    self->portraitModesOpen = true;
    lv_label_set_text(self->portraitMenuTitleLabel, "SELECT MODE");
    lv_label_set_text(self->portraitMenuInfoLabel, "Choose a machine mode.");
    self->rerender = true;
}
void DefaultUI::portraitNavProfilesEvent(lv_event_t *e) {
    static_cast<DefaultUI *>(lv_event_get_user_data(e))->onProfileSwitch();
}
void DefaultUI::portraitNavMenuEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->portraitWifiOpen = false;
    self->portraitMenuOpen = true;
    self->portraitModesOpen = false;
    lv_label_set_text(self->portraitMenuTitleLabel, "GAGGIMATE MENU");
    lv_label_set_text(self->portraitMenuInfoLabel, "Select a mode, check device status, or return to brewing.");
    self->rerender = true;
}
void DefaultUI::portraitModeBrewEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->controller->deactivate();
    self->controller->setMode(MODE_BREW);
    self->changeScreen(SCREEN_ID_BREW_SCREEN);
}
void DefaultUI::portraitModeSteamEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->controller->deactivate();
    if (!self->controller->isSteamControlsAvailable()) {
        self->controller->setMode(MODE_STEAM);
        self->controller->activate();
    }
    self->portraitMenuOpen = false;
    self->portraitModesOpen = false;
    self->changeScreen(SCREEN_ID_STEAM_SCREEN);
}
void DefaultUI::portraitModeWaterEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->controller->deactivate();
    self->controller->setMode(MODE_WATER);
    self->changeScreen(SCREEN_ID_WATER_SCREEN);
}
void DefaultUI::portraitModeGrindEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->controller->deactivate();
    self->controller->setMode(MODE_GRIND);
    self->changeScreen(SCREEN_ID_GRIND_SCREEN);
}
void DefaultUI::portraitMenuBackEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->portraitMenuOpen = false;
    self->portraitModesOpen = false;
    self->rerender = true;
}
void DefaultUI::portraitMenuInfoEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    const String info = String(self->controller->getSystemStateMessage()) + "\n" +
                        (WiFi.status() == WL_CONNECTED ? "Wi-Fi: " + WiFi.localIP().toString() : "Wi-Fi: disconnected") +
                        "\nDisplay: " + BUILD_GIT_VERSION +
                        "\nController: " + self->controller->getSystemInfo().version.c_str();
    lv_label_set_text(self->portraitMenuTitleLabel, "DEVICE STATUS");
    lv_label_set_text(self->portraitMenuInfoLabel, info.c_str());
    self->rerender = true;
}
void DefaultUI::portraitMenuStandbyEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->controller->activateStandby();
    self->changeScreen(SCREEN_ID_STANDBY_SCREEN);
}
void DefaultUI::portraitMenuWifiEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->portraitMenuOpen = false;
    self->portraitModesOpen = false;
    self->portraitWifiOpen = true;
    const wifi_mode_t wifiMode = WiFi.getMode();
    self->apActive = wifiMode == WIFI_MODE_AP || wifiMode == WIFI_MODE_APSTA;
    self->wifiConnected = WiFi.status() == WL_CONNECTED;
    if (self->apActive || self->wifiConnected) {
        lv_obj_clear_flag(self->portraitWifiQr, LV_OBJ_FLAG_HIDDEN);
        self->updateAccessQrCode(self->portraitWifiQr);
    } else {
        lv_obj_add_flag(self->portraitWifiQr, LV_OBJ_FLAG_HIDDEN);
    }
    self->rerender = true;
}
void DefaultUI::portraitWifiBackEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->portraitWifiOpen = false;
    self->portraitMenuOpen = true;
    self->portraitModesOpen = false;
    lv_label_set_text(self->portraitMenuTitleLabel, "GAGGIMATE MENU");
    lv_label_set_text(self->portraitMenuInfoLabel, "Select a mode, configure Wi-Fi, or check device status.");
    self->rerender = true;
}
void DefaultUI::portraitActionPressedEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    self->portraitActionLongPressConsumed = false;
    self->portraitActionFlushActive = false;
}
void DefaultUI::portraitActionLongPressedEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    if ((self->currentScreen != SCREEN_ID_BREW_SCREEN && self->currentScreen != SCREEN_ID_STATUS_SCREEN) ||
        self->controller->isActive())
        return;
    self->portraitActionLongPressConsumed = true;
    // Holding the idle brew button starts a flush; the release ends it.
    self->controller->onFlush();
    self->onTouchFlushStart();
    self->portraitActionFlushActive = self->touchFlushHeld;
    self->rerender = true;
}
void DefaultUI::portraitActionReleasedEvent(lv_event_t *e) {
    auto *self = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    if (self->portraitActionFlushActive) {
        self->portraitActionFlushActive = false;
        if (self->touchFlushHeld) {
            self->touchFlushHeld = false;
            self->controller->onFlushRelease();
        }
    } else if (!self->portraitActionLongPressConsumed) {
        portraitStartStopEvent(e);
    }
    self->portraitActionLongPressConsumed = false;
    self->rerender = true;
}
#endif



void DefaultUI::setupState() {
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SET_DOSE_STATE, IntegerValue(0));
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SET_DOSE_AVAILABLE, BooleanValue(false));
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SCALE_WEIGHT_CURRENT, currentWeight);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_GRIND_WEIGHT_TARGET, grindWeightTarget);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_GRIND_TIME_TARGET, grindTimeTarget);

    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SYSTEM, systemStatus);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_WARNINGS, warnings);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_PREVIEW_PROFILE, previewProfileInfo);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_SELECTED_PROFILE, selectedProfileInfo);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_BOILER, boiler);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_UI_FLAGS, uiFlags);
    eez::flow::setGlobalVariable(FLOW_GLOBAL_VARIABLE_BREW_PROCESS_INFO, brewProcess);

    updateState();
    updateSystemStatus();
    updateProfileInfo();
    updateBoiler();
    updateBrewProcess();

    effect_mgr.use_effect([this]() { return currentScreen == SCREEN_ID_INFO_SCREEN; },
                          [this]() { updateAccessQrCode(objects.qrcode); }, &wifiConnected, &apActive);
    effect_mgr.use_effect([this]() { return currentScreen == SCREEN_ID_WELCOME_SCREEN; },
                          [this]() { updateAccessQrCode(objects.qrcode_welcome); }, &wifiConnected, &apActive);
    effect_mgr.use_effect([this]() { return currentScreen == SCREEN_ID_MENU_SCREEN_NEW; },
                          [this]() {
                              int radius = 135;
                              int count = 4;
                              if (!grindAvailable)
                                  count--;
                              if (dualBoiler)
                                  count--;
                              int step = 360 / count;
                              int rotationOffset = count == 4 ? 45 : count == 2 ? 90 : 0;
                              positionMenuIcon(objects.btn_brew_1, step * 0 - rotationOffset, radius);
                              positionMenuIcon(objects.btn_steam_1, step * 1 - rotationOffset, radius);
                              positionMenuIcon(objects.btn_water_1, step * 2 - rotationOffset, radius);
                              positionMenuIcon(objects.btn_grind_1, step * 3 - rotationOffset, radius);
                              // positionMenuIcon(objects.btn_settings_1, step * (3 + iconOffset) - rotationOffset, radius);
                          },
                          &grindAvailable);
}

// AP mode: join-network QR (the captive portal opens the web UI); on Wi-Fi: the device URL.
void DefaultUI::updateAccessQrCode(lv_obj_t *qrcode) {
    String content = "";
    if (apActive) {
        // WIFI: QR syntax — escape \ ; , : " in the password per the spec.
        const String pw = controller->getSettings().getWifiApPassword();
        String escaped;
        escaped.reserve(pw.length() + 4);
        for (size_t i = 0; i < pw.length(); i++) {
            const char c = pw.charAt(i);
            if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"') {
                escaped += '\\';
            }
            escaped += c;
        }
        if (escaped.isEmpty()) {
            content = "WIFI:S:GaggiMate;;;;";
        } else {
            content = "WIFI:S:GaggiMate;T:WPA;P:" + escaped + ";;";
        }
    } else if (wifiConnected) {
        content = "http://" + WiFi.localIP().toString() + "/";
    }
    if (content == "" || qrcode == nullptr) {
        return;
    }
    lv_qrcode_update(qrcode, content.c_str(), content.length());
}

void DefaultUI::handleScreenChange() {
    // Wait for an animated screen load (the startup fade) to finish. Interrupting it makes LVGL 8
    // finish the load early and, with auto-delete set, delete the screen being loaded instead of
    // the previous one, then load the deleted screen (crash on a mode change right after boot).
    if (lv_disp_get_default()->scr_to_load != nullptr)
        return;
    if (currentScreen != targetScreen) {
        if (currentScreen == SCREEN_ID_BREW_SCREEN)
            brewConfirmVisible = false; // leaving the brew screen dismisses the confirm overlay
        if (targetScreen == SCREEN_ID_STANDBY_SCREEN) {
            standbyEnterTime = ::millis();
        } else if (currentScreen == SCREEN_ID_STANDBY_SCREEN) {
            const ::Settings &settings = controller->getSettings();
            setBrightness(settings.getMainBrightness());
        }
        eez_flow_set_screen(targetScreen, LV_SCR_LOAD_ANIM_NONE, 0, 0);
        // Dial widgets are created lazily by EEZ, so apply the current choice after
        // the new screen's pair of indicators exists.
        applyGaugeSetpointStyle(gaugeSetpointsInside);
        animateGaugeTicks(isShortTickScreen(currentScreen, tickChartMode), isShortTickScreen(targetScreen, tickChartMode));
        rerender = true;
    }
}

// Collect every lv_meter under obj (the dial gauges) so their tick length can be animated together.
void DefaultUI::collectMeters(lv_obj_t *obj) {
    const uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *child = lv_obj_get_child(obj, i);
        if (gaugeCount < 4 && lv_obj_check_type(child, &lv_meter_class)) {
            gaugeMeters[gaugeCount++] = child;
        }
        collectMeters(child);
    }
}

void DefaultUI::setGaugeTickLength(int32_t len) {
    const int16_t insidePivotX = GAUGE_SETPOINT_INSIDE_PIVOT_X - (GAUGE_TICK_LONG - len);
    for (uint8_t i = 0; i < gaugeCount; i++) {
        auto *meter = reinterpret_cast<lv_meter_t *>(gaugeMeters[i]);
        auto *scale = static_cast<lv_meter_scale_t *>(_lv_ll_get_head(&meter->scale_ll));
        if (scale != nullptr) {
            scale->tick_length = static_cast<uint16_t>(len);
        }
        for (auto *indicator = static_cast<lv_meter_indicator_t *>(_lv_ll_get_head(&meter->indicator_ll)); indicator != nullptr;
             indicator = static_cast<lv_meter_indicator_t *>(_lv_ll_get_next(&meter->indicator_ll, indicator))) {
            if (indicator->type == LV_METER_INDICATOR_TYPE_NEEDLE_IMG &&
                indicator->type_data.needle_img.src == &img_indicator_small_inside) {
                indicator->type_data.needle_img.pivot.x = insidePivotX;
            }
        }
        lv_obj_invalidate(gaugeMeters[i]);
    }
}

void DefaultUI::applyGaugeSetpointStyle(bool inside) { applyGaugeSetpointVisibility(lv_scr_act(), inside); }

void DefaultUI::gaugeTickAnimCb(void *var, int32_t v) { static_cast<DefaultUI *>(var)->setGaugeTickLength(v); }

void DefaultUI::animateGaugeTicks(bool fromShort, bool toShort) {
    const int32_t fromLen = fromShort ? GAUGE_TICK_SHORT : GAUGE_TICK_LONG;
    const int32_t toLen = toShort ? GAUGE_TICK_SHORT : GAUGE_TICK_LONG;

    lv_anim_del(this, gaugeTickAnimCb); // cancel any in-flight tick animation
    gaugeCount = 0;
    collectMeters(lv_scr_act());
    if (gaugeCount == 0) {
        return;
    }
    // Start at the previous screen's length so the ticks morph continuously in both directions.
    setGaugeTickLength(fromLen);
    if (fromLen == toLen) {
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, this);
    lv_anim_set_exec_cb(&a, gaugeTickAnimCb);
    lv_anim_set_values(&a, fromLen, toLen);
    lv_anim_set_time(&a, GAUGE_TICK_ANIM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void DefaultUI::positionMenuIcon(lv_obj_t *obj, int angle, int radius) {
    int x = sin(angle * M_PI / 180) * radius;
    int y = -1 * cos(angle * M_PI / 180) * radius;
    lv_obj_set_pos(obj, x, y);
}

void DefaultUI::updateState() {
    const auto &settings = controller->getSettings();
    mode = controller->getMode();
    currentTemp = static_cast<int>(controller->getCurrentTemp());
    targetTemp = static_cast<int>(controller->getTargetTemp());
    pressureAvailable = controller->getSystemInfo().capabilities.pressure ? 1 : 0;
    wifiConnected = WiFi.status() == WL_CONNECTED;
    grindAvailable = settings.isSmartGrindActive() ||
                     (!controller->getSystemInfo().capabilities.dualBoiler && settings.getAltRelayFunction() == ALT_RELAY_GRIND);
    dualBoiler = controller->getSystemInfo().capabilities.dualBoiler ? 1 : 0;

    uiFlags.brew_adjustments(brewScreenState == BrewScreenState::Settings);
    uiFlags.active(dualBoiler && currentScreen == SCREEN_ID_STEAM_SCREEN   ? controller->isSteamHeaterActive()
                   : dualBoiler && currentScreen == SCREEN_ID_WATER_SCREEN ? controller->isWaterValveActive()
                                                                           : controller->isActive());
    uiFlags.grind_active(controller->isGrindActive());
    uiFlags.grind_volumetric(controller->isVolumetricAvailable() && settings.isVolumetricTarget());
    uiFlags.heating_flash(heatingFlash);
    uiFlags.temperature_stable(controller->getWarnings().isTemperatureStable());
    uiFlags.has_prev_profile(currentProfileIdx > 0);
    uiFlags.brew_confirm_visible(brewConfirmVisible);
    uiFlags.profile_details_visible(profileDetailsVisible);
    const bool chartMode = settings.getStatusDisplayMode() == STATUS_DISPLAY_CHART && pressureAvailable && isChartShot();
    uiFlags.chart_mode(chartMode);
    uiFlags.steam_active(dualBoiler && controller->isSteamHeaterActive());
    if (chartMode != tickChartMode) {
        // Re-animate the ring when the mode flips while the status screen is open.
        if (currentScreen == SCREEN_ID_STATUS_SCREEN && currentScreen == targetScreen)
            animateGaugeTicks(!chartMode, chartMode);
        tickChartMode = chartMode;
    }
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        uiFlags.has_next_profile(currentProfileIdx + 1 < static_cast<int>(favoritedProfileIds.size()));
    }
}

// Pro hardware shows the chart for every brew except utility profiles; prefer the running brew's profile.
bool DefaultUI::isChartShot() {
    if (!initialized)
        return false;
    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getProcess();
    if (process == nullptr)
        process = controller->getLastProcess();
    if (process != nullptr && process->getType() == MODE_BREW)
        return !static_cast<BrewProcess *>(process)->profile.utility;
    return !profileManager->getSelectedProfile().utility;
}

void DefaultUI::updateSystemStatus() {
    const auto &settings = controller->getSettings();
    systemStatus.bluetooth(controller->getClientController()->isConnected());
    systemStatus.wifi(!apActive && WiFi.status() == WL_CONNECTED);
    const SystemState state = controller->getSystemState();
    const bool error = state != SYSTEM_READY;
    systemStatus.error(error);
    systemStatus.waiting_controller(state == SYSTEM_WAITING_CONTROLLER);
    const String errorLabel = error ? getErrorMessage() : "";
    if (stringChanged(systemStatus.error_label(), errorLabel.c_str()))
        systemStatus.error_label(errorLabel.c_str());
    systemStatus.volumetric_available(controller->isVolumetricAvailable());
    const auto dosing = SmartDose.getUIState();
    systemStatus.bluetooth_scales((currentScreen == SCREEN_ID_BREW_SCREEN && dosing.state != 0) ||
                                  controller->isScaleSourceHealthy(controller->getEffectiveScaleSource()));
    systemStatus.controller_version(controller->getSystemInfo().version.c_str());
    systemStatus.display_version(BUILD_GIT_VERSION);
    systemStatus.update_available(updateAvailable);
    systemStatus.in_menu(currentScreen == SCREEN_ID_MENU_SCREEN_NEW);
    systemStatus.pressure_available(pressureAvailable);
    systemStatus.grind_available(grindAvailable);
    systemStatus.mode(mode);
    systemStatus.dual_boiler(dualBoiler);
    const String ip = apActive ? String("4.4.4.1") : WiFi.localIP().toString();
    if (stringChanged(systemStatus.ip(), ip.c_str()))
        systemStatus.ip(ip.c_str());
    const String network = apActive ? String("GaggiMate") : systemStatus.wifi() ? settings.getWifiSsid() : String("Disconnected");
    if (stringChanged(systemStatus.network(), network.c_str()))
        systemStatus.network(network.c_str());
    systemStatus.ap_active(apActive);

    char timeBuf[12] = "";
    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 5)) {
        strftime(timeBuf, sizeof(timeBuf), settings.isClock24hFormat() ? "%H:%M" : "%I:%M %p", &timeinfo);
        if (!settings.isClock24hFormat() && timeBuf[0] == '0')
            timeBuf[0] = ' ';
    }
    if (stringChanged(systemStatus.time(), timeBuf))
        systemStatus.time(timeBuf);
}

void DefaultUI::updateWarnings() {
    const WarningManager &wm = controller->getWarnings();
    warnings.waterWarn(wm.isWarn(WARNING_WATER));
    warnings.waterError(wm.isError(WARNING_WATER));
    warnings.flushWarn(wm.isWarn(WARNING_FLUSH));
    warnings.flushError(wm.isError(WARNING_FLUSH));
    warnings.switchWarn(wm.isWarn(WARNING_SWITCH));
    warnings.switchError(wm.isError(WARNING_SWITCH));
    warnings.scaleConnectedWarn(wm.isWarn(WARNING_SCALE_CONNECTED));
    warnings.scaleConnectedError(wm.isError(WARNING_SCALE_CONNECTED));
    warnings.scaleBatteryWarn(wm.isWarn(WARNING_SCALE_BATTERY));
    warnings.scaleBatteryError(wm.isError(WARNING_SCALE_BATTERY));
    warnings.temperatureWarn(wm.isWarn(WARNING_TEMPERATURE));
    warnings.temperatureError(wm.isError(WARNING_TEMPERATURE));
    warnings.cleanWarn(wm.isWarn(WARNING_BACKFLUSH) || wm.isWarn(WARNING_DESCALING));
    warnings.cleanError(wm.isError(WARNING_BACKFLUSH) || wm.isError(WARNING_DESCALING));
    const String labels = wm.getLabels();
    if (stringChanged(warnings.labels(), labels.c_str()))
        warnings.labels(labels.c_str());
}

static void populateProfileInfo(ProfileInfoValue &info, const Profile &profile, bool isCurrent, bool hasImage, bool imageLoaded) {
    char timeBuf[12];
    formatDuration(static_cast<unsigned long>(profile.getTotalDuration() * 1000.0f), timeBuf, sizeof(timeBuf));
    if (stringChanged(info.name(), profile.label.c_str()))
        info.name(profile.label.c_str());
    info.temperature(profile.temperature);
    if (stringChanged(info.time(), timeBuf))
        info.time(timeBuf);
    info.phases(static_cast<int>(profile.getPhaseCount()));
    info.steps(static_cast<int>(profile.phases.size()));
    info.is_volumetric(profile.isVolumetric());
    info.is_current(isCurrent);
    info.target_weight(profile.getTotalVolume());
    info.is_pro(profile.type == "pro");
    info.has_image(hasImage);
    info.image_loaded(imageLoaded);
}

void DefaultUI::updateProfileInfo() {
    if (!initialized) {
        return;
    }
    const Profile &selected = profileManager->getSelectedProfile();
    const auto imageLoaded = [this](const String &id) { return imageShown != nullptr && imageShownId == id; };
    bool populated = false;
    bool selectedHasImage = false;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        // The profile task always puts the selected profile first.
        selectedHasImage = !favoritedProfileIds.empty() && favoritedProfileIds[0] == selected.id && favoritedHasImage[0];
        if (!favoritedProfiles.empty() && currentProfileIdx >= 0 &&
            currentProfileIdx < static_cast<int>(favoritedProfiles.size())) {
            populateProfileInfo(previewProfileInfo, favoritedProfiles[currentProfileIdx],
                                favoritedProfileIds[currentProfileIdx] == selected.id, favoritedHasImage[currentProfileIdx],
                                imageLoaded(favoritedProfileIds[currentProfileIdx]));
            populated = true;
        }
    }
    populateProfileInfo(selectedProfileInfo, selected, true, selectedHasImage, imageLoaded(selected.id));
    selectedProfileInfo.dirty(profileDirty);
    if (!populated) {
        populateProfileInfo(previewProfileInfo, selected, true, selectedHasImage, imageLoaded(selected.id));
    }
}

void DefaultUI::updateBoiler() {
    const ::Settings &settings = controller->getSettings();
    bool showSteamTemp = dualBoiler && currentScreen == SCREEN_ID_STEAM_SCREEN;
    boiler.current_temperature(showSteamTemp ? controller->getCurrentSteamTemp() : controller->getCurrentTemp());
    boiler.target_temperature(showSteamTemp ? controller->getTargetSteamTemp() : controller->getTargetTemp());
    boiler.current_pressure(pressure);
    boiler.target_pressure(controller->getTargetPressure());
    boiler.max_temperature(160.0f);
    boiler.max_pressure(settings.getPressureScaling());
}

// Mirror the live BrewProcess into brew_process_info; every field must stay valid/typed or the StatusScreen flow aborts.
void DefaultUI::updateBrewProcess() {
    if (!initialized) {
        return;
    }

    const Profile &selected = profileManager->getSelectedProfile();
    char buf[12];

    // Profile-derived defaults so the struct is valid even before a process runs.
    formatDuration(static_cast<unsigned long>(selected.getTotalDuration() * 1000.0f), buf, sizeof(buf));
    brewProcess.profile_temperature(selected.temperature);
    if (stringChanged(brewProcess.profile_time(), buf))
        brewProcess.profile_time(buf);
    brewProcess.profile_phases(static_cast<int>(selected.getPhaseCount()));
    brewProcess.profile_steps(static_cast<int>(selected.phases.size()));
    brewProcess.profile_is_volumetric(selected.isVolumetric());
    brewProcess.profile_is_current(true);
    brewProcess.profile_target_weight(selected.getTotalVolume());
    brewProcess.boiler_target_temperature(controller->getTargetTemp());
    brewProcess.current_flow(controller->getCurrentPumpFlow());

    // Hold the process lock across every deref below — the logic/AsyncTCP/BLE tasks delete
    // the process at any time (GM-147).
    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getProcess();
    if (process == nullptr) {
        process = controller->getLastProcess();
    }
    const bool validBrew = process != nullptr && process->getType() == MODE_BREW;
    if (!validBrew) {
        if (stringChanged(brewProcess.phase_type(), ""))
            brewProcess.phase_type("");
        if (stringChanged(brewProcess.phase_name(), ""))
            brewProcess.phase_name("");
        brewProcess.phase_value_current(0.0f);
        brewProcess.phase_value_target(0.0f);
        brewProcess.phase_value_is_weight(false);
        if (stringChanged(brewProcess.elapsed_time(), "0:00"))
            brewProcess.elapsed_time("0:00");
        brewProcess.elapsed_percentage(0.0f);
        brewProcess.is_complete(false);
        return;
    }

    auto *bp = static_cast<BrewProcess *>(process);
    if (bp->profile.phases.empty() || bp->phaseIndex >= bp->profile.phases.size()) {
        // Object is mid-mutation/invalid: keep the last valid values.
        return;
    }

    const Phase phase = bp->currentPhase;
    const bool active = process->isActive();

    // Live profile fields from the running process.
    formatDuration(bp->getTotalDuration(), buf, sizeof(buf));
    brewProcess.profile_temperature(bp->profile.temperature);
    if (stringChanged(brewProcess.profile_time(), buf))
        brewProcess.profile_time(buf);
    brewProcess.profile_phases(static_cast<int>(bp->profile.getPhaseCount()));
    brewProcess.profile_steps(static_cast<int>(bp->profile.phases.size()));
    brewProcess.profile_is_volumetric(bp->target == ProcessTarget::VOLUMETRIC);
    brewProcess.profile_target_weight(bp->getBrewVolume());
    brewProcess.boiler_target_temperature(bp->getTemperature());
    brewProcess.current_volume(bp->currentVolume);

    const char *phaseType = phase.phase == PhaseType::PHASE_TYPE_BREW ? "BREW" : "INFUSION";
    if (stringChanged(brewProcess.phase_type(), phaseType))
        brewProcess.phase_type(phaseType);

    String phaseName = "Finished";
    if (active) {
        phaseName = phase.name;
    } else if (controller->getSettings().isDelayAdjust() && !process->isComplete()) {
        phaseName = "Calibrating...";
    }
    if (stringChanged(brewProcess.phase_name(), phaseName.c_str()))
        brewProcess.phase_name(phaseName.c_str());

    unsigned long now = ::millis();
    if (!active && bp->finished > 0) {
        now = bp->finished;
    }
    const unsigned long elapsedMs = (bp->processStarted > 0 && now >= bp->processStarted) ? now - bp->processStarted : 0;
    formatDuration(elapsedMs, buf, sizeof(buf));
    if (stringChanged(brewProcess.elapsed_time(), buf))
        brewProcess.elapsed_time(buf);

    const bool weightTarget = bp->target == ProcessTarget::VOLUMETRIC && phase.hasVolumetricTarget();
    brewProcess.phase_value_is_weight(weightTarget);
    if (weightTarget) {
        float target = 0.0f;
        Target volumetricTarget = phase.getVolumetricTarget();
        if (volumetricTarget.type == TargetType::TARGET_TYPE_VOLUMETRIC) {
            target = volumetricTarget.value;
        } else if (volumetricTarget.type == TargetType::TARGET_TYPE_RATIO && bp->profile.dose > 0.0f) {
            target = volumetricTarget.value * bp->profile.dose;
        }
        const float current = static_cast<float>(bp->currentVolume);
        brewProcess.phase_value_current(current);
        brewProcess.phase_value_target(target);
        brewProcess.elapsed_percentage(target > 0.0f ? clampPercentage(current / target * 100.0f) : 0.0f);
    } else {
        const unsigned long phaseElapsed =
            (bp->currentPhaseStarted > 0 && now >= bp->currentPhaseStarted) ? now - bp->currentPhaseStarted : 0;
        const float current = phaseElapsed / 1000.0f;
        const float target = bp->getPhaseDuration() / 1000.0f;
        brewProcess.phase_value_current(current);
        brewProcess.phase_value_target(target);
        brewProcess.elapsed_percentage(target > 0.0f ? clampPercentage(current / target * 100.0f) : 0.0f);
    }

    brewProcess.is_complete(process->isComplete());
    brewProcess.shot_max_pressure(shotMaxPressure);
    brewProcess.shot_avg_flow(shotFlowSamples > 0 ? shotFlowSum / shotFlowSamples : 0.0f);
}

void DefaultUI::updateMenuScreen() {
    // menu screen has no dynamic content to refresh
}

void DefaultUI::setupShotChart() {
    shotChart = objects.shot_chart;
    styleTrendChart(shotChart, SHOT_CHART_POINTS);
    for (int i = 0; i < SHOT_SERIES_COUNT; i++) {
        shotSeries[i] = lv_chart_add_series(shotChart, lv_color_hex(0), LV_CHART_AXIS_PRIMARY_Y);
        lv_chart_set_ext_y_array(shotChart, shotSeries[i], shotPoints[i]);
    }
    applyShotChartTheme();
    lv_obj_add_event_cb(shotChart, shotChartDrawCb, LV_EVENT_DRAW_PART_BEGIN, this);
    lv_obj_add_event_cb(shotChart, shotChartDrawCb, LV_EVENT_DRAW_PART_END, this);
    lv_obj_add_event_cb(shotChart, shotChartBackgroundCb, LV_EVENT_DRAW_MAIN_BEGIN, this);
    if (shotHistory == nullptr) {
        shotHistory = static_cast<ShotSample *>(ps_malloc(SHOT_HISTORY_POINTS * sizeof(ShotSample)));
        resetShotChart(controller->getTargetTemp(), 0.0f);
    } else {
        renderShotChart(); // screen was recreated; redraw from the kept history
    }
}

void DefaultUI::applyShotChartTheme() {
    if (shotChart == nullptr)
        return;
    const int theme = currentThemeMode >= 0 ? currentThemeMode : 0;
    for (int i = 0; i < SHOT_SERIES_COUNT; i++)
        lv_chart_set_series_color(shotChart, shotSeries[i], lv_color_hex(theme_colors[theme][SHOT_THEME_COLORS[i]]));
    lv_chart_refresh(shotChart);
}

void DefaultUI::resetShotChart(float targetTemperature, float targetWeight) {
    shotHistoryStart = 0;
    shotHistoryCount = 0;
    shotPhasePending = false;
    lastShotSample = 0;
    shotFlowRange = SHOT_FLOW_RANGE_DEFAULT;
    shotWeightRange = targetWeight > 0.0f ? growShotRange(10.0f, targetWeight * 1.1f, 10.0f) : SHOT_WEIGHT_RANGE_DEFAULT;
    shotTempMin = targetTemperature - SHOT_TEMP_RANGE;
    shotTempMax = targetTemperature + SHOT_TEMP_RANGE;
    renderShotChart();
}

void DefaultUI::updateShotChart() {
#ifdef GAGGIMATE_WAVESHARE_164_V1_1
    // The portrait target owns a native chart instead of the generated EEZ chart.
    if (shotChart == nullptr)
        return;
#else
    if (objects.shot_chart == nullptr)
        return;
    if (objects.shot_chart != shotChart)
        setupShotChart();
#endif

    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getProcess();
    if (process == nullptr || process->getType() != MODE_BREW || !process->isActive()) {
        if (shotChartLive) {
            shotChartLive = false;
            zoomOutShotChart();
        }
        return;
    }
    auto *bp = static_cast<BrewProcess *>(process);
    const bool volumetric = controller->isVolumetricAvailable();
    if (bp->processStarted != shotChartStarted) {
        shotChartStarted = bp->processStarted;
        shotChartLive = true;
        lv_anim_del(this, shotChartZoomAnimCb);
        shotChartZoom = 0.0f;
        shotMaxPressure = 0.0f;
        shotFlowSum = 0.0f;
        shotFlowSamples = 0;
        resetShotChart(bp->getTemperature(), volumetric ? static_cast<float>(bp->getBrewVolume()) : 0.0f);
        shotPhaseIndex = bp->phaseIndex;
    }
    if (bp->phaseIndex != shotPhaseIndex) {
        shotPhaseIndex = bp->phaseIndex;
        shotPhasePending = true;
    }
    const unsigned long now = ::millis();
    if (lastShotSample != 0 && now - lastShotSample < SHOT_CHART_SAMPLE_INTERVAL)
        return;
    // Advance by the interval, not to now, so the coarse UI tick doesn't stretch the 30 s window.
    const bool behind = lastShotSample == 0 || now - lastShotSample >= 2 * SHOT_CHART_SAMPLE_INTERVAL;
    lastShotSample = behind ? now : lastShotSample + SHOT_CHART_SAMPLE_INTERVAL;
    addShotChartSample(volumetric ? static_cast<float>(bp->currentVolume) : -1.0f);
}

void DefaultUI::addShotChartSample(float weight) {
    if (shotHistory == nullptr)
        return;
    const float pressure = pressureAvailable ? controller->getCurrentPressure() : NAN;
    const float flow = controller->getCurrentPumpFlow();
    const float targetPressure = pressureAvailable ? controller->getTargetPressure() : NAN;
    const float targetFlow = controller->getTargetFlow();
    const float pressureForRange = pressureAvailable ? pressure : 0.0f;
    const float targetPressureForRange = pressureAvailable ? targetPressure : 0.0f;
    shotFlowRange = growShotRange(shotFlowRange,
                                  LV_MAX(LV_MAX(pressureForRange, flow), LV_MAX(targetPressureForRange, targetFlow)), 2.0f);
    shotWeightRange = growShotRange(shotWeightRange, weight, 10.0f);
    if (pressureAvailable)
        shotMaxPressure = LV_MAX(shotMaxPressure, pressure);
    shotFlowSum += flow;
    shotFlowSamples++;

    // Oldest sample is overwritten once the 2 min history is full.
    if (shotHistoryCount == SHOT_HISTORY_POINTS) {
        shotHistoryStart = (shotHistoryStart + 1) % SHOT_HISTORY_POINTS;
        shotHistoryCount--;
    }
    ShotSample &sample = shotHistory[(shotHistoryStart + shotHistoryCount) % SHOT_HISTORY_POINTS];
    sample.values[SHOT_PRESSURE] = pressure;
    sample.values[SHOT_TARGET_PRESSURE] = targetPressure > 0.0f ? targetPressure : NAN;
    sample.values[SHOT_FLOW] = flow;
    sample.values[SHOT_TARGET_FLOW] = targetFlow > 0.0f ? targetFlow : NAN;
    sample.values[SHOT_TEMPERATURE] = controller->getCurrentTemp();
    sample.values[SHOT_WEIGHT] = weight >= 0.0f ? weight : NAN;
    sample.phaseStart = shotPhasePending;
    shotPhasePending = false;
    shotHistoryCount++;
    renderShotChart();
}

// Zoom from the live window out to the whole shot; the window's left edge eases back to the shot start.
void DefaultUI::zoomOutShotChart() {
    lv_anim_del(this, shotChartZoomAnimCb);
    if (shotHistoryCount <= SHOT_CHART_POINTS) {
        shotChartZoom = 1.0f; // the whole shot is already visible
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, this);
    lv_anim_set_exec_cb(&a, shotChartZoomAnimCb);
    lv_anim_set_values(&a, 0, SHOT_ZOOM_ANIM_STEPS);
    lv_anim_set_time(&a, SHOT_ZOOM_ANIM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
}

void DefaultUI::shotChartZoomAnimCb(void *var, int32_t value) {
    auto *ui = static_cast<DefaultUI *>(var);
    ui->shotChartZoom = static_cast<float>(value) / SHOT_ZOOM_ANIM_STEPS;
    if (ui->shotChart != nullptr && ui->shotChart == objects.shot_chart)
        ui->renderShotChart();
}

// Samples the history window ending at the latest sample; zoom 0 shows the last 30 s, zoom 1 the whole shot.
void DefaultUI::renderShotChart() {
    const int total = shotHistory != nullptr ? shotHistoryCount : 0;
    const int count = LV_MIN(total, SHOT_CHART_POINTS);
    const float windowStart = (total - count) * (1.0f - shotChartZoom);
    const float step = count > 1 ? (total - 1 - windowStart) / (count - 1) : 0.0f;
    int previous = -1;
    for (int j = 0; j < SHOT_CHART_POINTS; j++) {
        shotPhaseMarks[j] = false;
        if (j >= count) {
            for (auto &series : shotPoints)
                series[j] = LV_CHART_POINT_NONE;
            continue;
        }
        const int pick = j == count - 1 ? total - 1 : lroundf(windowStart + j * step);
        // A point carries a phase mark if any sample it skips over started a phase.
        for (int k = previous < 0 ? pick : previous + 1; k <= pick; k++)
            shotPhaseMarks[j] |= shotHistory[(shotHistoryStart + k) % SHOT_HISTORY_POINTS].phaseStart;
        previous = pick;
        const ShotSample &sample = shotHistory[(shotHistoryStart + pick) % SHOT_HISTORY_POINTS];
        for (int i = 0; i < SHOT_SERIES_COUNT; i++) {
            const float value = sample.values[i];
            if (std::isnan(value))
                shotPoints[i][j] = LV_CHART_POINT_NONE;
            else if (i == SHOT_TEMPERATURE)
                shotPoints[i][j] = scaleShotValue(value, shotTempMin, shotTempMax);
            else
                shotPoints[i][j] = scaleShotValue(value, 0.0f, i == SHOT_WEIGHT ? shotWeightRange : shotFlowRange);
        }
    }
    shotPointCount = count;
    lv_chart_refresh(shotChart);
}

void DefaultUI::shotChartBackgroundCb(lv_event_t *e) {
    auto *ui = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    const int theme = ui->currentThemeMode >= 0 ? ui->currentThemeMode : 0;
    drawTrendGuides(e, theme, ui->shotPhaseMarks, ui->shotPointCount, SHOT_CHART_POINTS);
}

void DefaultUI::shotChartDrawCb(lv_event_t *e) {
    auto *dsc = lv_event_get_draw_part_dsc(e);
    if (dsc == nullptr || dsc->part != LV_PART_ITEMS || dsc->line_dsc == nullptr || dsc->sub_part_ptr == nullptr)
        return;
    auto *ui = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    int index = 0;
    while (index < SHOT_SERIES_COUNT && ui->shotSeries[index] != dsc->sub_part_ptr)
        index++;
    if (index == SHOT_SERIES_COUNT)
        return;

    if (lv_event_get_code(e) == LV_EVENT_DRAW_PART_BEGIN) {
        styleTrendLine(dsc->line_dsc, SHOT_IS_TARGET[index]);
        return;
    }

    if (SHOT_IS_TARGET[index] || dsc->p2 == nullptr || dsc->id != ui->shotPointCount - 2)
        return;
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.radius = LV_RADIUS_CIRCLE;
    dot.bg_color = dsc->line_dsc->color;
    dot.bg_opa = LV_OPA_COVER;
    const lv_area_t area = {
        static_cast<lv_coord_t>(dsc->p2->x - SHOT_DOT_RADIUS), static_cast<lv_coord_t>(dsc->p2->y - SHOT_DOT_RADIUS),
        static_cast<lv_coord_t>(dsc->p2->x + SHOT_DOT_RADIUS), static_cast<lv_coord_t>(dsc->p2->y + SHOT_DOT_RADIUS)};
    lv_draw_rect(dsc->draw_ctx, &dot, &area);
}

// Show the preview profile's image once the profile task has loaded it, and redraw the pro chart when the previewed profile
// changes.
void DefaultUI::updateProfilePreview() {
    if (currentScreen != SCREEN_ID_NEW_PROFILE_SCREEN || objects.profile_preview == nullptr)
        return;
    String id;
    bool hasImage = false;
    bool isPro = false;
    Profile profile;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        if (currentProfileIdx < 0 || currentProfileIdx >= static_cast<int>(favoritedProfiles.size()))
            return;
        id = favoritedProfileIds[currentProfileIdx];
        hasImage = favoritedHasImage[currentProfileIdx];
        isPro = favoritedProfiles[currentProfileIdx].type == "pro";
        if (isPro && (id != profileChartId || profilesGeneration != profileChartGeneration)) {
            profile = favoritedProfiles[currentProfileIdx];
            profileChartId = id;
            profileChartGeneration = profilesGeneration;
        }
    }

    uint8_t *pixels = nullptr;
    {
        std::lock_guard<std::mutex> guard(imageMutex);
        const String wanted = hasImage ? id : String();
        if (wanted != imageWantedId) {
            imageWantedId = wanted;
            imageRequest++;
        }
        if (imagePending != nullptr && imagePendingId == imageWantedId) {
            pixels = imagePending;
            imagePending = nullptr;
        }
    }
    if (pixels != nullptr) {
        // Alternate descriptors so LVGL sees a new source; the old pixels are freed once replaced.
        imageDscIndex ^= 1;
        lv_img_dsc_t &dsc = imageDsc[imageDscIndex];
        dsc.header.always_zero = 0;
        dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
        dsc.header.w = profile_image::SIZE;
        dsc.header.h = profile_image::SIZE;
        dsc.data_size = profile_image::FILE_BYTES - profile_image::HEADER_BYTES;
        dsc.data = pixels;
        lv_img_set_src(objects.profile_preview, &dsc);
        free(imageShown);
        imageShown = pixels;
        imageShownId = id;
    } else if (imageShown != nullptr && imageShownId != id) {
        lv_img_set_src(objects.profile_preview, nullptr); // don't flash the previous profile's image while loading
        free(imageShown);
        imageShown = nullptr;
        imageShownId = "";
    }
    // EEZ hides the image widget until its pixels are in place; a sourceless image would draw LVGL's "No data".
    previewProfileInfo.image_loaded(imageShown != nullptr && imageShownId == id);

    lv_obj_t *chart = objects.profile_chart;
    if (!isPro || chart == nullptr)
        return;
    if (chart != profileChart) {
        setupProfileChart(chart);
        profileChartGeneration = -1; // re-render into the new chart
    }
    if (!profile.id.isEmpty())
        renderProfileChart(profile);
}

void DefaultUI::setupProfileChart(lv_obj_t *chart) {
    profileChart = chart;
    styleTrendChart(chart, PROFILE_CHART_POINTS);
    const int theme = currentThemeMode >= 0 ? currentThemeMode : 0;
    for (int i = 0; i < 2; i++) {
        profileSeries[i] = lv_chart_add_series(chart, lv_color_hex(PROFILE_COLORS[theme][i]), LV_CHART_AXIS_PRIMARY_Y);
        lv_chart_set_ext_y_array(chart, profileSeries[i], profilePoints[i]);
    }
    lv_obj_add_event_cb(chart, profileChartDrawCb, LV_EVENT_DRAW_PART_BEGIN, this);
    lv_obj_add_event_cb(chart, profileChartBackgroundCb, LV_EVENT_DRAW_MAIN_BEGIN, this);
}

// Same simulation as the web UI's ExtendedProfileChart: the pump target ramps per transition, the other value is a limit.
void DefaultUI::renderProfileChart(const Profile &profile) {
    const float total = profile.getTotalDuration();
    float pressure[PROFILE_CHART_POINTS] = {};
    float flow[PROFILE_CHART_POINTS] = {};
    bool pressureTarget[PROFILE_CHART_POINTS] = {};
    bool phaseMarks[PROFILE_CHART_POINTS] = {};
    bool phasePending = false;
    int out = 0;
    float maxValue = PROFILE_CHART_MIN_RANGE;

    if (!profile.phases.empty() && total > 0.0f) {
        size_t phaseIndex = 0;
        float time = 0.0f;
        float phaseTime = 0.0f;
        float currentPressure = 0.0f;
        float currentFlow = 0.0f;
        float startPressure = 0.0f;
        float startFlow = 0.0f;
        float effectivePressure = profile.phases[0].pumpAdvanced.pressure;
        float effectiveFlow = profile.phases[0].pumpAdvanced.flow;
        while (phaseIndex < profile.phases.size() && out < PROFILE_CHART_POINTS) {
            const Phase &phase = profile.phases[phaseIndex];
            const bool simple = phase.pumpIsSimple;
            const bool isPressure = !simple && phase.pumpAdvanced.target == PumpTarget::PUMP_TARGET_PRESSURE;
            const float transition = phase.transition.duration > 0.0f ? phase.transition.duration : phase.duration;
            const float alpha = transition > 0.0f ? applyEasing(phaseTime / transition, phase.transition.type) : 1.0f;
            const float limitPressure = simple ? 0.0f : phase.pumpAdvanced.pressure;
            const float limitFlow = simple ? 0.0f : phase.pumpAdvanced.flow;
            currentFlow = !simple && !isPressure ? startFlow + (effectiveFlow - startFlow) * alpha : limitFlow;
            currentPressure = isPressure ? startPressure + (effectivePressure - startPressure) * alpha : limitPressure;
            while (out < PROFILE_CHART_POINTS && time >= total * out / (PROFILE_CHART_POINTS - 1)) {
                pressure[out] = LV_MAX(currentPressure, 0.0f);
                flow[out] = LV_MAX(currentFlow, 0.0f);
                pressureTarget[out] = isPressure;
                phaseMarks[out] = phasePending;
                phasePending = false;
                maxValue = LV_MAX(maxValue, LV_MAX(pressure[out], flow[out]));
                out++;
            }
            time += PROFILE_CHART_STEP;
            phaseTime += PROFILE_CHART_STEP;
            if (phaseTime >= phase.duration) {
                phaseTime = 0.0f;
                if (++phaseIndex < profile.phases.size()) {
                    phasePending = true;
                    startFlow = currentFlow;
                    startPressure = currentPressure;
                    const PumpAdvanced &next = profile.phases[phaseIndex].pumpAdvanced;
                    effectiveFlow = next.flow == -1 ? currentFlow : next.flow;
                    effectivePressure = next.pressure == -1 ? currentPressure : next.pressure;
                }
            }
        }
    }

    const float range = growShotRange(PROFILE_CHART_MIN_RANGE, maxValue * 1.1f, 2.0f);
    for (int i = 0; i < PROFILE_CHART_POINTS; i++) {
        const bool valid = i < out;
        const bool lastValid = out > 0 && i >= out;
        const int src = lastValid ? out - 1 : i;
        profilePoints[0][i] = valid || lastValid ? scaleShotValue(pressure[src], 0.0f, range) : LV_CHART_POINT_NONE;
        profilePoints[1][i] = valid || lastValid ? scaleShotValue(flow[src], 0.0f, range) : LV_CHART_POINT_NONE;
        profilePointIsTarget[0][i] = pressureTarget[src];
        profilePointIsTarget[1][i] = !pressureTarget[src];
        profilePhaseMarks[i] = valid && phaseMarks[i];
    }
    lv_chart_refresh(profileChart);
}

// The controlled value draws solid, the limit dashed (as in the web UI).
void DefaultUI::profileChartDrawCb(lv_event_t *e) {
    auto *dsc = lv_event_get_draw_part_dsc(e);
    if (dsc == nullptr || dsc->part != LV_PART_ITEMS || dsc->line_dsc == nullptr || dsc->sub_part_ptr == nullptr)
        return;
    auto *ui = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    const int series = ui->profileSeries[0] == dsc->sub_part_ptr ? 0 : ui->profileSeries[1] == dsc->sub_part_ptr ? 1 : -1;
    if (series < 0 || dsc->id >= PROFILE_CHART_POINTS)
        return;
    styleTrendLine(dsc->line_dsc, !ui->profilePointIsTarget[series][dsc->id], PROFILE_LINE_WIDTH);
}

void DefaultUI::profileChartBackgroundCb(lv_event_t *e) {
    auto *ui = static_cast<DefaultUI *>(lv_event_get_user_data(e));
    const int theme = ui->currentThemeMode >= 0 ? ui->currentThemeMode : 0;
    drawTrendGuides(e, theme, ui->profilePhaseMarks, PROFILE_CHART_POINTS, PROFILE_CHART_POINTS);
}

String DefaultUI::getErrorMessage() { return controller->getSystemStateMessage(); }

void DefaultUI::applyTheme() {
    const ::Settings &settings = controller->getSettings();
    int newThemeMode = settings.getThemeMode();
#ifndef GAGGIMATE_SIM // Amoled-specific black theme override is device-only
    if (newThemeMode == 0 && panelDriver == AmoledDisplayDriver::getInstance()) {
        newThemeMode = THEME_ID_AMOLED_DARK;
    }
#endif

    if (newThemeMode != currentThemeMode) {
        currentThemeMode = newThemeMode;
        // Via EEZ so its selected index updates too; on-demand screens (new profile) read it when created.
        static const char *const THEME_NAMES[] = {"Dark", "Light", "AmoledDark"};
        eez_flow_set_theme(THEME_NAMES[currentThemeMode]);
        applyShotChartTheme();
        if (profileChart != nullptr) {
            for (int i = 0; i < 2; i++)
                lv_chart_set_series_color(profileChart, profileSeries[i], lv_color_hex(PROFILE_COLORS[currentThemeMode][i]));
            lv_chart_refresh(profileChart);
        }
    }
}

void DefaultUI::loopTask(void *arg) {
    auto *ui = static_cast<DefaultUI *>(arg);
    while (true) {
        ui->loop();
        vTaskDelay(25 / portTICK_PERIOD_MS);
    }
}

void DefaultUI::profileLoopTask(void *arg) {
    auto *ui = static_cast<DefaultUI *>(arg);
    while (true) {
        ui->loopProfiles();
        vTaskDelay(25 / portTICK_PERIOD_MS);
    }
}
