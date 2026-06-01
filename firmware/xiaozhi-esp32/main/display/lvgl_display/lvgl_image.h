#pragma once

#include <lvgl.h>


// Wrap around lv_img_dsc_t
class LvglImage {
public:
    virtual const lv_img_dsc_t* image_dsc() const = 0;
    virtual bool IsGif() const { return false; }
    virtual ~LvglImage() = default;
};


class LvglRawImage : public LvglImage {
public:
    LvglRawImage(void* data, size_t size);
    virtual const lv_img_dsc_t* image_dsc() const override { return &image_dsc_; }
    virtual bool IsGif() const;

private:
    lv_img_dsc_t image_dsc_;
};

class LvglCBinImage : public LvglImage {
public:
    LvglCBinImage(void* data);
    virtual ~LvglCBinImage();
    virtual const lv_img_dsc_t* image_dsc() const override { return image_dsc_; }

private:
    lv_img_dsc_t* image_dsc_ = nullptr;
};

class LvglSourceImage : public LvglImage {
public:
    LvglSourceImage(const lv_img_dsc_t* image_dsc) : image_dsc_(image_dsc) {}
    virtual const lv_img_dsc_t* image_dsc() const override { return image_dsc_; }

private:
    const lv_img_dsc_t* image_dsc_;
};

class LvglAllocatedImage : public LvglImage {
public:
    LvglAllocatedImage(void* data, size_t size);
    LvglAllocatedImage(void* data, size_t size, int width, int height, int stride, int color_format);
    virtual ~LvglAllocatedImage();
    virtual const lv_img_dsc_t* image_dsc() const override { return &image_dsc_; }

private:
    lv_img_dsc_t image_dsc_;
};

// Non-owning image: wraps a caller-owned pixel buffer for display WITHOUT taking
// ownership. Unlike LvglAllocatedImage, the (default) destructor does NOT free the
// buffer. Use this to bypass LVGL's free-on-destroy and avoid a redundant copy when the
// buffer's lifetime is already managed elsewhere.
//
// CONTRACT (the caller MUST guarantee):
//  - the buffer stays valid AND unmodified for as long as the preview references it
//    (i.e. until SetPreviewImage is replaced/cleared), and
//  - no other task rewrites/reallocs the buffer while LVGL is rendering it.
// Violating either gives a use-after-free or a torn frame. (e.g. StackChanCamera::frame_
// is stable between captures, so the photo-confirm preview can safely borrow it.)
class LvglBorrowedImage : public LvglImage {
public:
    LvglBorrowedImage(const void* data, size_t size, int width, int height, int stride, int color_format);
    virtual const lv_img_dsc_t* image_dsc() const override { return &image_dsc_; }

private:
    lv_img_dsc_t image_dsc_;
};