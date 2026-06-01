/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <display/lvgl_display/lvgl_display.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_timer.h>
#include <memory>
#include <functional>

class StackChanAvatarDisplay : public LvglDisplay {
private:
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_       = nullptr;
    int speaking_modifier_id_           = -1;
    int idle_motion_modifier_id_        = -1;
    int idle_expression_modifier_id_    = -1;
    int blink_modifier_id_              = -1;
    bool is_sleeping_                   = false;
    uint8_t idle_motion_level_          = 2;

    lv_obj_t* preview_image_                         = nullptr;
    esp_timer_handle_t preview_timer_                = nullptr;
    std::unique_ptr<LvglImage> preview_image_cached_ = nullptr;
    bool face_overlay_active_                        = false;
    lv_obj_t* camera_button_                         = nullptr;
    lv_obj_t* image_confirm_panel_                   = nullptr;
    bool camera_button_visible_                      = false;
    std::function<void(bool accepted)> image_confirm_callback_;

    void CreateIdleMotionModifier();
    void CreateCameraButton();
    void RefreshCameraButton();
    void CloseImageConfirmation(bool accepted);
    void ApplyFaceOverlayLocked(bool on);
    void SetPreviewImageLocked(std::unique_ptr<LvglImage> image, bool restart_timer);

protected:
    virtual bool Lock(int timeout_ms = 0) override;
    virtual void Unlock() override;

public:
    StackChanAvatarDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width, int height,
                           int offset_x, int offset_y, bool mirror_x, bool mirror_y, bool swap_xy);
    virtual ~StackChanAvatarDisplay();

    void InitializeLcdThemes();

    // Override Display methods to control Robot
    virtual void SetEmotion(const char* emotion) override;
    virtual void SetChatMessage(const char* role, const char* content) override;
    virtual void OnChatMessageComplete() override;
    virtual void ClearChatMessages() override;
    virtual void SetPreviewImage(std::unique_ptr<LvglImage> image) override;
    void SetDetectionPreviewImage(std::unique_ptr<LvglImage> image, bool face_overlay);
    // Best-effort variant for the detection hot path: takes the LVGL lock with a short timeout.
    // Returns false (publishing nothing) if the renderer is busy, so the caller (person_tracker)
    // never blocks on the lock. The blocking SetDetectionPreviewImage stays for the photo path.
    bool TrySetDetectionPreviewImage(std::unique_ptr<LvglImage> image, bool face_overlay, int timeout_ms);
    // Person-tracking lock indicator: when `on`, crop the avatar panel to the face box and lift
    // it above the camera preview. `off` restores the normal full-screen avatar panel.
    void SetFaceOverlay(bool on);
    virtual void SetCameraButtonVisible(bool visible) override;
    virtual void ShowImageConfirmation(std::function<void(bool accepted)> callback) override;
    virtual void UpdateStatusBar(bool update_all = false) override;
    virtual void SetupUI() override;
    virtual void SetTheme(Theme* theme) override;
    virtual void SetStatus(const char* status) override;
    virtual void ShowNotification(const char* notification, int duration_ms = 3000) override;

    void LvglLock();
    void LvglUnlock();
    lv_disp_t* GetLvglDisplay();
};
