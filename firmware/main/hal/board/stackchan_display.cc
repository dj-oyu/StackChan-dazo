/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "stackchan_display.h"
#include <esp_log.h>
#include <esp_err.h>
#include <esp_lvgl_port.h>
#include <esp_psram.h>
#include <vector>
#include <cstring>
#include <src/misc/cache/lv_cache.h>
#include <settings.h>
#include <lvgl.h>
#include <lvgl_theme.h>
#include <stackchan/stackchan.h>
#include <assets/lang_config.h>
#include <hal/hal.h>
#include <application.h>

using namespace stackchan;
using namespace stackchan::avatar;

#define TAG "StackChanAvatarDisplay"

LV_FONT_DECLARE(BUILTIN_TEXT_FONT);
LV_FONT_DECLARE(BUILTIN_ICON_FONT);
LV_FONT_DECLARE(font_awesome_30_4);

// Have to register themes, so the asset apply can update the text font
void StackChanAvatarDisplay::InitializeLcdThemes()
{
    auto text_font       = std::make_shared<LvglBuiltInFont>(&BUILTIN_TEXT_FONT);
    auto icon_font       = std::make_shared<LvglBuiltInFont>(&BUILTIN_ICON_FONT);
    auto large_icon_font = std::make_shared<LvglBuiltInFont>(&font_awesome_30_4);

    // light theme
    auto light_theme = new LvglTheme("light");
    light_theme->set_background_color(lv_color_hex(0xFFFFFF));        // rgb(255, 255, 255)
    light_theme->set_text_color(lv_color_hex(0x000000));              // rgb(0, 0, 0)
    light_theme->set_chat_background_color(lv_color_hex(0xE0E0E0));   // rgb(224, 224, 224)
    light_theme->set_user_bubble_color(lv_color_hex(0x00FF00));       // rgb(0, 128, 0)
    light_theme->set_assistant_bubble_color(lv_color_hex(0xDDDDDD));  // rgb(221, 221, 221)
    light_theme->set_system_bubble_color(lv_color_hex(0xFFFFFF));     // rgb(255, 255, 255)
    light_theme->set_system_text_color(lv_color_hex(0x000000));       // rgb(0, 0, 0)
    light_theme->set_border_color(lv_color_hex(0x000000));            // rgb(0, 0, 0)
    light_theme->set_low_battery_color(lv_color_hex(0x000000));       // rgb(0, 0, 0)
    light_theme->set_text_font(text_font);
    light_theme->set_icon_font(icon_font);
    light_theme->set_large_icon_font(large_icon_font);

    // dark theme
    auto dark_theme = new LvglTheme("dark");
    dark_theme->set_background_color(lv_color_hex(0x000000));        // rgb(0, 0, 0)
    dark_theme->set_text_color(lv_color_hex(0xFFFFFF));              // rgb(255, 255, 255)
    dark_theme->set_chat_background_color(lv_color_hex(0x1F1F1F));   // rgb(31, 31, 31)
    dark_theme->set_user_bubble_color(lv_color_hex(0x00FF00));       // rgb(0, 128, 0)
    dark_theme->set_assistant_bubble_color(lv_color_hex(0x222222));  // rgb(34, 34, 34)
    dark_theme->set_system_bubble_color(lv_color_hex(0x000000));     // rgb(0, 0, 0)
    dark_theme->set_system_text_color(lv_color_hex(0xFFFFFF));       // rgb(255, 255, 255)
    dark_theme->set_border_color(lv_color_hex(0xFFFFFF));            // rgb(255, 255, 255)
    dark_theme->set_low_battery_color(lv_color_hex(0xFF0000));       // rgb(255, 0, 0)
    dark_theme->set_text_font(text_font);
    dark_theme->set_icon_font(icon_font);
    dark_theme->set_large_icon_font(large_icon_font);

    auto& theme_manager = LvglThemeManager::GetInstance();
    theme_manager.RegisterTheme("light", light_theme);
    theme_manager.RegisterTheme("dark", dark_theme);
}

StackChanAvatarDisplay::StackChanAvatarDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                                               int width, int height, int offset_x, int offset_y, bool mirror_x,
                                               bool mirror_y, bool swap_xy)
    : LvglDisplay(), panel_io_(panel_io), panel_(panel)
{
    width_  = width;
    height_ = height;

    // Initialize LCD themes
    InitializeLcdThemes();

    // Load theme from settings
    Settings settings("display", false);
    std::string theme_name = settings.GetString("theme", "light");
    current_theme_         = LvglThemeManager::GetInstance().GetTheme(theme_name);

    // Draw white screen
    std::vector<uint16_t> buffer(width_, 0xFFFF);
    for (int y = 0; y < height_; y++) {
        esp_lcd_panel_draw_bitmap(panel_, 0, y, width_, y + 1, buffer.data());
    }

    // Set the display to on
    ESP_LOGI(TAG, "Turning display on");
    {
        esp_err_t __err = esp_lcd_panel_disp_on_off(panel_, true);
        if (__err == ESP_ERR_NOT_SUPPORTED) {
            ESP_LOGW(TAG, "Panel does not support disp_on_off; assuming ON");
        } else {
            ESP_ERROR_CHECK(__err);
        }
    }

    ESP_LOGI(TAG, "Initialize LVGL library");
    lv_init();

#if CONFIG_SPIRAM
    // lv image cache, currently only PNG is supported
    size_t psram_size_mb = esp_psram_get_size() / 1024 / 1024;
    if (psram_size_mb >= 8) {
        lv_image_cache_resize(2 * 1024 * 1024, true);
        ESP_LOGI(TAG, "Use 2MB of PSRAM for image cache");
    } else if (psram_size_mb >= 2) {
        lv_image_cache_resize(512 * 1024, true);
        ESP_LOGI(TAG, "Use 512KB of PSRAM for image cache");
    }
#endif

    ESP_LOGI(TAG, "Initialize LVGL port");
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    // port_cfg.task_priority   = 20;
    port_cfg.task_priority = 3;
#if CONFIG_SOC_CPU_CORES_NUM > 1
    port_cfg.task_affinity = 1;
#endif
    lvgl_port_init(&port_cfg);

    ESP_LOGI(TAG, "Adding LCD display");
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle      = panel_io_,
        .panel_handle   = panel_,
        .control_handle = nullptr,
        .buffer_size    = static_cast<uint32_t>(width_ * 20),
        .double_buffer  = false,
        .trans_size     = 0,
        .hres           = static_cast<uint32_t>(width_),
        .vres           = static_cast<uint32_t>(height_),
        .monochrome     = false,
        .rotation =
            {
                .swap_xy  = swap_xy,
                .mirror_x = mirror_x,
                .mirror_y = mirror_y,
            },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags =
            {
                // Draw buffer kept in internal DMA RAM. Moving it to PSRAM (buff_spiram=1) was tried
                // to free ~12.5KB internal for the UHD model, but measurement showed it made runtime
                // free-internal SPIKIER (median 53KB->39KB, dips to 25KB near OOM) — PSRAM-sourced SPI
                // flushes transiently pressure internal — so it's a net loss for sizing the model's
                // internal budget. Reverted.
                .buff_dma     = 1,
                .buff_spiram  = 0,
                .sw_rotate    = 0,
                .swap_bytes   = 1,
                .full_refresh = 0,
                .direct_mode  = 0,
            },
    };

    display_ = lvgl_port_add_disp(&display_cfg);
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add display");
        return;
    }

    if (offset_x != 0 || offset_y != 0) {
        lv_display_set_offset(display_, offset_x, offset_y);
    }

    // Create a timer to hide the preview image
    esp_timer_create_args_t preview_timer_args = {
        .callback =
            [](void* arg) {
                StackChanAvatarDisplay* display = static_cast<StackChanAvatarDisplay*>(arg);
                display->SetPreviewImage(nullptr);
            },
        .arg                   = this,
        .dispatch_method       = ESP_TIMER_TASK,
        .name                  = "preview_timer",
        .skip_unhandled_events = false,
    };
    esp_timer_create(&preview_timer_args, &preview_timer_);

    // Create boot logo label if not warm boot
    if (GetHAL().getWarmRebootTarget() < 0) {
        ESP_LOGI(TAG, "Create boot logo label");
        Lock();
        {
            uitk::lvgl_cpp::ScreenActive screen;
            screen.setBgColor(lv_color_hex(0x000000));
        }
        GetHAL().bootLogo = std::make_unique<BootLogo>();
        Unlock();
    }

    // Robot will be created later in SetupXiaoZhiUI()
}

StackChanAvatarDisplay::~StackChanAvatarDisplay()
{
    ESP_LOGI(TAG, "Destroying StackChanAvatarDisplay");

    if (preview_timer_ != nullptr) {
        esp_timer_stop(preview_timer_);
        esp_timer_delete(preview_timer_);
    }

    if (preview_image_ != nullptr) {
        lv_obj_del(preview_image_);
    }
    if (camera_button_ != nullptr) {
        lv_obj_del(camera_button_);
    }
    if (image_confirm_panel_ != nullptr) {
        lv_obj_del(image_confirm_panel_);
    }

    auto& stackchan = GetStackChan();
    if (stackchan.hasAvatar()) {
        stackchan.resetAvatar();
    }
}

bool StackChanAvatarDisplay::Lock(int timeout_ms)
{
    return lvgl_port_lock(timeout_ms);
}

void StackChanAvatarDisplay::Unlock()
{
    lvgl_port_unlock();
}

lv_disp_t* StackChanAvatarDisplay::GetLvglDisplay()
{
    return display_;
}

#include <hal/board/hal_bridge.h>

void StackChanAvatarDisplay::SetupUI()
{
    // Prevent duplicate calls - if already called, return early
    if (setup_ui_called_) {
        ESP_LOGW(TAG, "SetupUI() called multiple times, skipping duplicate call");
        return;
    }

    Display::SetupUI();  // Mark SetupUI as called

    auto& stackchan = GetStackChan();

    if (stackchan.hasAvatar()) {
        ESP_LOGW(TAG, "Avatar already created");
        return;
    }

    DisplayLockGuard lock(this);

    ESP_LOGI(TAG, "Creating Stack-chan Avatar...");

    auto avatar = std::make_unique<DefaultAvatar>();
    avatar->init(lv_screen_active());
    avatar->getPanel()->onClick().connect([]() {
        if (hal_bridge::is_xiaozhi_ready()) {
            hal_bridge::toggle_xiaozhi_chat_state();
        }
    });

    stackchan.attachAvatar(std::move(avatar));
    stackchan.addModifier(std::make_unique<BreathModifier>());
    blink_modifier_id_ = stackchan.addModifier(std::make_unique<BlinkModifier>());
    stackchan.addModifier(std::make_unique<HeadPetModifier>());
    stackchan.addModifier(std::make_unique<ImuEventModifier>());
    // Aims the head at a detected person (camera + UHD esp-dl). Arbitrates with
    // idle motion via PersonTracker::engaged(), so order vs the idle modifier
    // (which is added/removed dynamically) does not matter. The detection task
    // itself is launched separately in Hal::startXiaozhi().
    stackchan.addModifier(std::make_unique<PersonTrackModifier>());

    preview_image_ = lv_image_create(lv_screen_active());
    lv_obj_set_size(preview_image_, 320, 240);
    lv_obj_align(preview_image_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);

    // Camera button is NOT created here: it's created on conversation enter and
    // destroyed in standby by SetStatus(), so it never shows during boot/activation.

    // GetHAL().startStackChanAutoUpdate(24);

    auto config        = hal_bridge::get_xiaozhi_config();
    idle_motion_level_ = config.idleRandomMovementLevel;

    ESP_LOGI(TAG, "Avatar created and started");
}

void StackChanAvatarDisplay::CreateCameraButton()
{
    if (camera_button_ != nullptr) {
        RefreshCameraButton();
        return;
    }

    camera_button_ = lv_btn_create(lv_screen_active());
    lv_obj_set_size(camera_button_, 48, 48);
    lv_obj_align(camera_button_, LV_ALIGN_TOP_RIGHT, -8, 8);
    // Enlarge the touch/hit area well beyond the 48x48 icon so it is easy to tap.
    lv_obj_set_ext_click_area(camera_button_, 40);
    lv_obj_add_flag(camera_button_, LV_OBJ_FLAG_FLOATING);
    lv_obj_remove_flag(camera_button_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(camera_button_, 24, LV_PART_MAIN);
    lv_obj_set_style_bg_color(camera_button_, lv_color_hex(0x111111), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(camera_button_, LV_OPA_90, LV_PART_MAIN);
    lv_obj_set_style_border_width(camera_button_, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(camera_button_, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(camera_button_, 0, LV_PART_MAIN);

    lv_obj_t* camera_body = lv_obj_create(camera_button_);
    lv_obj_remove_style_all(camera_body);
    lv_obj_set_size(camera_body, 26, 18);
    lv_obj_align(camera_body, LV_ALIGN_CENTER, 0, 2);
    lv_obj_set_style_radius(camera_body, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(camera_body, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(camera_body, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t* camera_top = lv_obj_create(camera_button_);
    lv_obj_remove_style_all(camera_top);
    lv_obj_set_size(camera_top, 10, 5);
    lv_obj_align_to(camera_top, camera_body, LV_ALIGN_OUT_TOP_LEFT, 4, 2);
    lv_obj_set_style_radius(camera_top, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(camera_top, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(camera_top, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t* lens = lv_obj_create(camera_button_);
    lv_obj_remove_style_all(lens);
    lv_obj_set_size(lens, 10, 10);
    lv_obj_align(lens, LV_ALIGN_CENTER, 0, 2);
    lv_obj_set_style_radius(lens, 5, LV_PART_MAIN);
    lv_obj_set_style_bg_color(lens, lv_color_hex(0x111111), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(lens, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_add_event_cb(
        camera_button_,
        [](lv_event_t* e) {
            (void)e;
            Application::GetInstance().RequestCameraAttachment();
        },
        LV_EVENT_CLICKED, nullptr);

    RefreshCameraButton();
}

void StackChanAvatarDisplay::RefreshCameraButton()
{
    if (camera_button_ == nullptr) {
        return;
    }

    // Hide the camera button during wake-word standby: it's only useful mid-conversation
    // (the AI takes photos via its own tools), so it just clutters the idle face.
    if (camera_button_visible_ && !hal_bridge::is_xiaozhi_idle() && image_confirm_panel_ == nullptr) {
        lv_obj_remove_flag(camera_button_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(camera_button_);
    } else {
        lv_obj_add_flag(camera_button_, LV_OBJ_FLAG_HIDDEN);
    }
}

void StackChanAvatarDisplay::LvglLock()
{
    if (!Lock(30000)) {
        ESP_LOGE("Display", "Failed to lock display");
    }
}

void StackChanAvatarDisplay::LvglUnlock()
{
    Unlock();
}

void StackChanAvatarDisplay::CreateIdleMotionModifier()
{
    auto& stackchan = GetStackChan();

    switch (idle_motion_level_) {
        case 0:
            idle_motion_modifier_id_ = -1;
            return;
        case 1:
            // calm
            idle_motion_modifier_id_ = stackchan.addModifier(std::make_unique<IdleMotionModifier>(20000, 40000));
            return;
        case 3:
            // lively
            idle_motion_modifier_id_ = stackchan.addModifier(std::make_unique<IdleMotionModifier>(5000, 10000));
            return;
        case 2:
        default:
            // moderate (was 4-8 s; raised to reduce servo-noise frequency / fidgetiness)
            idle_motion_modifier_id_ = stackchan.addModifier(std::make_unique<IdleMotionModifier>(10000, 20000));
            return;
    }
}

void StackChanAvatarDisplay::SetEmotion(const char* emotion)
{
    auto& stackchan = GetStackChan();

    if (!stackchan.hasAvatar() || !emotion) {
        return;
    }

    DisplayLockGuard lock(this);

    // ESP_LOGE(TAG, "SetEmotion: %s", emotion);

    auto& avatar = stackchan.avatar();

    // Map emotion string to stackchan::Emotion
    if (strcmp(emotion, "neutral") == 0) {
        avatar.setEmotion(Emotion::Neutral);
    } else if (strcmp(emotion, "happy") == 0) {
        avatar.setEmotion(Emotion::Happy);
    } else if (strcmp(emotion, "laughing") == 0) {
        avatar.setEmotion(Emotion::Happy);
    } else if (strcmp(emotion, "angry") == 0) {
        avatar.setEmotion(Emotion::Angry);
    } else if (strcmp(emotion, "sad") == 0) {
        avatar.setEmotion(Emotion::Sad);
    } else if (strcmp(emotion, "crying") == 0) {
        avatar.setEmotion(Emotion::Sad);
    } else if (strcmp(emotion, "sleepy") == 0) {
        avatar.setEmotion(Emotion::Sleepy);
        avatar.setSpeech("Zzz…");
        is_sleeping_ = true;
        // avatar.mouth().setWeight(10);

        // Stop idle motion
        ESP_LOGW(TAG, "Stop idle motion");
        if (idle_motion_modifier_id_ >= 0) {
            stackchan.removeModifier(idle_motion_modifier_id_);
            idle_motion_modifier_id_ = -1;
            stackchan.removeModifier(idle_expression_modifier_id_);
            idle_expression_modifier_id_ = -1;
        }

        // Return to default pose
        auto& motion = GetStackChan().motion();
        motion.pitchServo().moveWithSpeed(0, 80);

    } else if (strcmp(emotion, "doubtful") == 0) {
        avatar.setEmotion(Emotion::Doubt);
    } else {
        ESP_LOGW(TAG, "Unknown emotion: %s, using NEUTRAL", emotion);
        avatar.setEmotion(Emotion::Neutral);
    }

    // Resync blink modifier base eye weights
    auto blink_modifier = static_cast<BlinkModifier*>(stackchan.getModifier(blink_modifier_id_));
    if (blink_modifier) {
        blink_modifier->resyncEyeWeights();
    }
}

void StackChanAvatarDisplay::SetChatMessage(const char* role, const char* content)
{
    if (!setup_ui_called_) {
        ESP_LOGW(TAG, "SetChatMessage('%s', '%s') called before SetupUI() - message will be lost!", role, content);
    }

    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        return;
    }

    // ESP_LOGE(TAG, "SetChatMessage: role=%s, content=%s", role ? role : "null", content ? content : "null");

    DisplayLockGuard lock(this);

    if (strcmp(role, "system") == 0) {
        stackchan.avatar().setSpeech(content);
    } else if (strcmp(role, "assistant") == 0) {
        stackchan.avatar().setSpeech(content);
    }
}

void StackChanAvatarDisplay::OnChatMessageComplete()
{
    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        return;
    }
    DisplayLockGuard lock(this);
    stackchan.avatar().onSpeechComplete();
}

void StackChanAvatarDisplay::ClearChatMessages()
{
    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        return;
    }

    DisplayLockGuard lock(this);

    stackchan.avatar().clearSpeech();

    ESP_LOGI(TAG, "Chat messages cleared");
}

void StackChanAvatarDisplay::SetPreviewImage(std::unique_ptr<LvglImage> image)
{
    DisplayLockGuard lock(this);
    ApplyFaceOverlayLocked(false);
    SetPreviewImageLocked(std::move(image), true);
}

void StackChanAvatarDisplay::SetPreviewImageLocked(std::unique_ptr<LvglImage> image, bool restart_timer)
{
    if (preview_image_ == nullptr) {
        return;
    }

    if (image == nullptr) {
        esp_timer_stop(preview_timer_);
        lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
        preview_image_cached_.reset();
        return;
    }

    preview_image_cached_ = std::move(image);
    auto img_dsc          = preview_image_cached_->image_dsc();
    // Set image source and show preview image
    lv_image_set_src(preview_image_, img_dsc);
    if (img_dsc->header.w > 0 && img_dsc->header.h > 0) {
        // Scale to fit width
        lv_image_set_scale(preview_image_, 256 * width_ / img_dsc->header.w);
    }
    // No antialiasing: the detection preview is a heavily downsampled grayscale frame
    // scaled up, so nearest-neighbor gives a crisp mosaic instead of a blur. Harmless
    // for the photo preview, which is shown at native size (no scaling).
    lv_image_set_antialias(preview_image_, false);

    lv_obj_remove_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
    if (!face_overlay_active_) {
        lv_obj_move_foreground(preview_image_);
    }
    if (restart_timer) {
        esp_timer_stop(preview_timer_);
        ESP_ERROR_CHECK(esp_timer_start_once(preview_timer_, 6000 * 1000));
    }
}

void StackChanAvatarDisplay::SetDetectionPreviewImage(std::unique_ptr<LvglImage> image, bool face_overlay)
{
    DisplayLockGuard lock(this);
    if (image == nullptr) {
        ApplyFaceOverlayLocked(false);
        SetPreviewImageLocked(nullptr, true);
        return;
    }

    SetPreviewImageLocked(std::move(image), true);
    ApplyFaceOverlayLocked(face_overlay);
}

bool StackChanAvatarDisplay::TrySetDetectionPreviewImage(std::unique_ptr<LvglImage> image, bool face_overlay,
                                                         int timeout_ms)
{
    // Best-effort: if the lvgl_port render task holds the lock (mid-render+flush), bail out instead
    // of blocking the detection task on it. (lvgl_port_lock(0) waits forever, so pass a small
    // positive timeout for a real try-lock.) Mirrors SetDetectionPreviewImage's work otherwise.
    if (!Lock(timeout_ms)) {
        return false;
    }
    if (image == nullptr) {
        ApplyFaceOverlayLocked(false);
        SetPreviewImageLocked(nullptr, true);
    } else {
        SetPreviewImageLocked(std::move(image), true);
        ApplyFaceOverlayLocked(face_overlay);
    }
    Unlock();
    return true;
}

void StackChanAvatarDisplay::SetFaceOverlay(bool on)
{
    DisplayLockGuard lock(this);
    ApplyFaceOverlayLocked(on);
}

void StackChanAvatarDisplay::ApplyFaceOverlayLocked(bool on)
{
    if (face_overlay_active_ == on) {
        return;
    }

    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar() || preview_image_ == nullptr) {
        return;
    }
    auto* panel = static_cast<DefaultAvatar&>(stackchan.avatar()).getPanel();
    if (panel == nullptr) {
        return;
    }
    lv_obj_t* panel_obj = panel->get();
    if (on) {
        // Lock indicator: CROP the avatar's black panel down to a tight box around the face
        // (the face keeps its native size and every eyelid expression is the stock animation —
        // nothing is scaled), then lift it above the full-screen camera preview so the camera
        // shows in the frame around the face. The face elements (eyes x=±70, mouth (0,26) up to
        // 90×50, all with their look/blink offsets) fit inside this box, so no clipping is
        // needed. Cropping instead of scaling keeps the redraw / SPI-flush area down to just
        // this small box — the lightest possible composite.
        static constexpr int kFaceBoxW = 220;
        static constexpr int kFaceBoxH = 150;
        lv_obj_set_size(panel_obj, kFaceBoxW, kFaceBoxH);
        lv_obj_align(panel_obj, LV_ALIGN_CENTER, 0, 0);
        lv_obj_move_foreground(panel_obj);
        face_overlay_active_ = true;
    } else {
        // Restore the full-screen avatar; the foregrounded preview covers it while searching.
        lv_obj_set_size(panel_obj, 320, 240);
        lv_obj_align(panel_obj, LV_ALIGN_CENTER, 0, 0);
        if (preview_image_ != nullptr && !lv_obj_has_flag(preview_image_, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_move_foreground(preview_image_);
        }
        face_overlay_active_ = false;
    }
}

void StackChanAvatarDisplay::SetCameraButtonVisible(bool visible)
{
    DisplayLockGuard lock(this);
    // Records whether the camera feature is available; the actual button is
    // created/destroyed by SetStatus() on conversation enter/leave (see there).
    camera_button_visible_ = visible;
    if (!visible && camera_button_ != nullptr) {
        lv_obj_del(camera_button_);
        camera_button_ = nullptr;
    } else {
        RefreshCameraButton();
    }
}

void StackChanAvatarDisplay::ShowImageConfirmation(std::function<void(bool accepted)> callback)
{
    DisplayLockGuard lock(this);
    if (preview_image_ == nullptr || preview_image_cached_ == nullptr || lv_obj_has_flag(preview_image_, LV_OBJ_FLAG_HIDDEN)) {
        if (callback) {
            callback(false);
        }
        return;
    }

    image_confirm_callback_ = std::move(callback);
    esp_timer_stop(preview_timer_);
    lv_obj_move_foreground(preview_image_);

    if (camera_button_ != nullptr) {
        lv_obj_add_flag(camera_button_, LV_OBJ_FLAG_HIDDEN);
    }

    if (image_confirm_panel_ != nullptr) {
        lv_obj_del(image_confirm_panel_);
        image_confirm_panel_ = nullptr;
    }

    image_confirm_panel_ = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(image_confirm_panel_);
    lv_obj_set_size(image_confirm_panel_, width_, height_);
    lv_obj_align(image_confirm_panel_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(image_confirm_panel_, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(image_confirm_panel_, LV_OPA_40, LV_PART_MAIN);
    lv_obj_move_foreground(image_confirm_panel_);

    lv_obj_t* prompt = lv_label_create(image_confirm_panel_);
    lv_label_set_text(prompt, "Attach this photo?");
    lv_obj_set_style_text_color(prompt, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_bg_color(prompt, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(prompt, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_pad_all(prompt, 6, LV_PART_MAIN);
    lv_obj_align(prompt, LV_ALIGN_TOP_MID, 0, 8);

    lv_obj_t* reject = lv_btn_create(image_confirm_panel_);
    lv_obj_set_size(reject, 74, 46);
    lv_obj_align(reject, LV_ALIGN_BOTTOM_LEFT, 18, -12);
    lv_obj_set_style_bg_color(reject, lv_color_hex(0xB00020), LV_PART_MAIN);
    lv_obj_t* reject_label = lv_label_create(reject);
    lv_label_set_text(reject_label, "NG");
    lv_obj_center(reject_label);
    lv_obj_add_event_cb(
        reject,
        [](lv_event_t* e) {
            auto self = static_cast<StackChanAvatarDisplay*>(lv_event_get_user_data(e));
            self->CloseImageConfirmation(false);
        },
        LV_EVENT_CLICKED, this);

    lv_obj_t* accept = lv_btn_create(image_confirm_panel_);
    lv_obj_set_size(accept, 74, 46);
    lv_obj_align(accept, LV_ALIGN_BOTTOM_RIGHT, -18, -12);
    lv_obj_set_style_bg_color(accept, lv_color_hex(0x117A37), LV_PART_MAIN);
    lv_obj_t* accept_label = lv_label_create(accept);
    lv_label_set_text(accept_label, "OK");
    lv_obj_center(accept_label);
    lv_obj_add_event_cb(
        accept,
        [](lv_event_t* e) {
            auto self = static_cast<StackChanAvatarDisplay*>(lv_event_get_user_data(e));
            self->CloseImageConfirmation(true);
        },
        LV_EVENT_CLICKED, this);
}

void StackChanAvatarDisplay::CloseImageConfirmation(bool accepted)
{
    std::function<void(bool)> callback;
    callback = std::move(image_confirm_callback_);
    image_confirm_callback_ = nullptr;

    if (image_confirm_panel_ != nullptr) {
        lv_obj_del(image_confirm_panel_);
        image_confirm_panel_ = nullptr;
    }
    if (camera_button_ != nullptr) {
        RefreshCameraButton();
    }
    if (!accepted) {
        esp_timer_stop(preview_timer_);
        lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
        preview_image_cached_.reset();
    }
    if (callback) {
        callback(accepted);
    }
}

void StackChanAvatarDisplay::UpdateStatusBar(bool update_all)
{
}

void StackChanAvatarDisplay::SetTheme(Theme* theme)
{
    ESP_LOGI(TAG, "SetTheme: %s", theme->name().c_str());

    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        ESP_LOGE(TAG, "Avatar is invalid");
        return;
    }

    DisplayLockGuard lock(this);

    auto lvgl_theme = static_cast<LvglTheme*>(theme);
    auto text_font  = lvgl_theme->text_font()->font();

    stackchan.avatar().setSpeechTextFont((void*)text_font);
}

#include <hal/board/hal_bridge.h>
static bool _is_xiaozhi_ready = false;
static bool _is_xiaozhi_idle  = false;
bool hal_bridge::is_xiaozhi_ready()
{
    return _is_xiaozhi_ready;
}
bool hal_bridge::is_xiaozhi_idle()
{
    return _is_xiaozhi_idle;
}

void StackChanAvatarDisplay::SetStatus(const char* status)
{
    // ESP_LOGE(TAG, "SetStatus: %s", status);

    auto& stackchan = GetStackChan();
    if (!stackchan.hasAvatar()) {
        ESP_LOGE(TAG, "Avatar is invalid");
        return;
    }

    auto& avatar = stackchan.avatar();
    auto& motion = stackchan.motion();

    DisplayLockGuard lock(this);

    bool is_idle      = false;
    bool is_listening = false;

    if (strcmp(status, Lang::Strings::LISTENING) == 0) {
        if (speaking_modifier_id_ >= 0) {
            // Start speaking
            stackchan.removeModifier(speaking_modifier_id_);
            avatar.mouth().setWeight(0);
            speaking_modifier_id_ = -1;
        }

        GetHAL().setRgbColor(0, 0, 50, 0);
        GetHAL().refreshRgb();

    } else if (strcmp(status, Lang::Strings::STANDBY) == 0) {
        _is_xiaozhi_ready = true;

        if (speaking_modifier_id_ >= 0) {
            // Stop speaking
            stackchan.removeModifier(speaking_modifier_id_);
            avatar.mouth().setWeight(0);
            speaking_modifier_id_ = -1;
        }

        is_idle = true;

        GetHAL().setRgbColor(0, 0, 0, 0);
        GetHAL().refreshRgb();

    } else if (strcmp(status, Lang::Strings::SPEAKING) == 0) {
        if (speaking_modifier_id_ < 0) {
            speaking_modifier_id_ = stackchan.addModifier(std::make_unique<SpeakingModifier>(0, 180, false));
        }

        GetHAL().setRgbColor(0, 0, 0, 50);
        GetHAL().refreshRgb();
    } else {
        avatar.setSpeech(status);
    }

    if (is_idle) {
        // Start idle motion
        ESP_LOGW(TAG, "Start idle motion");
        if (idle_motion_modifier_id_ < 0) {
            if (idle_motion_level_ > 0) {
                CreateIdleMotionModifier();
            }
            idle_expression_modifier_id_ = stackchan.addModifier(std::make_unique<IdleExpressionModifier>());
        }

        _is_xiaozhi_idle = true;
    } else {
        // Stop idle motion
        ESP_LOGW(TAG, "Stop idle motion");
        if (idle_motion_modifier_id_ >= 0) {
            stackchan.removeModifier(idle_motion_modifier_id_);
            idle_motion_modifier_id_ = -1;
            stackchan.removeModifier(idle_expression_modifier_id_);
            idle_expression_modifier_id_ = -1;
        }

        // if (!is_listening) {
        //     // Return to default pose
        //     motion.pitchServo().moveWithSpeed(200, 350);
        //     motion.yawServo().moveWithSpeed(0, 350);
        // }

        _is_xiaozhi_idle = false;
    }

    // Drive the UHD person-tracker on/off with the conversation state: it runs (and shows the
    // camera preview) while idle, and is suspended for the duration of a conversation — freeing the
    // PSRAM bus + CPU for the audio pipeline; the head holds its position. This is the single
    // explicit on/off command; person_tracker does not poll agent state in its loop.
    hal_bridge::board_set_person_tracking_active(is_idle);

    // Clear sleep state
    if (is_sleeping_) {
        avatar.setSpeech("");
    }

    // Camera button lifecycle, driven by this state-transition event (runs once per
    // transition, not per frame): create the LVGL button only for the duration of a
    // conversation, and DESTROY it in standby so it frees its resources while idle.
    if (is_idle || !camera_button_visible_) {
        if (camera_button_ != nullptr) {
            lv_obj_del(camera_button_);
            camera_button_ = nullptr;
        }
    } else if (camera_button_ == nullptr && setup_ui_called_) {
        CreateCameraButton();
    } else {
        RefreshCameraButton();
    }
}

void StackChanAvatarDisplay::ShowNotification(const char* notification, int duration_ms)
{
}
