#include "mosaico_pixels.h"
#include <assert.h>
#include "../../agent/main/apps/photo.h"
#include "text.h"
#include <stdlib.h>
void draw_text(const Band &, int, int, int, uint16_t, const char *, const char *) {}
int text_width(const char *) { return 0; }
void fill_rect(const Band &, int, int, int, int, uint16_t) {}
static int shots;
static char *capture(uint16_t **preview) {
    ++shots;
    *preview = (uint16_t *)calloc(320*240, sizeof(uint16_t));
    return (char *)calloc(2, 1);
}
int main() {
    photo_action(PhotoTap::Open, capture);
    assert(photo_review() && !photo_take());
    photo_action(PhotoTap::Keep, capture);
    assert(!photo_review());
    photo_action(PhotoTap::Open, capture);
    assert(shots == 1);
    photo_action(PhotoTap::Discard, capture);
    assert(!photo_take() && !photo_review());
    photo_action(PhotoTap::Open, capture);
    photo_action(PhotoTap::Keep, capture);
    char *data = photo_take();
    assert(data && !photo_take() && shots == 2);
    free(data);
    photo_action(PhotoTap::Open, capture);
    photo_clear();
    assert(!photo_take() && !photo_review());
    photo_action(PhotoTap::Open, [](uint16_t **) -> char * { return nullptr; });
    assert(!photo_review() && !photo_take());
    PhotoTap tap;
    assert(tap.update(true, false, true, 80, 20) == PhotoTap::Pass);
    assert(tap.update(false, false, false, 0, 0) == PhotoTap::Pass);
    assert(tap.update(true, false, false, 80, 20) == PhotoTap::Pass);
    assert(tap.update(true, true, false, 80, 20) == PhotoTap::Pass);
    assert(tap.update(false, true, false, 0, 0) == PhotoTap::Pass);
    assert(tap.update(true, true, false, 80, 20) == PhotoTap::Block);
    assert(tap.update(false, true, false, 0, 0) == PhotoTap::Open);
    assert(tap.update(true, true, true, 210, 410) == PhotoTap::Block);
    assert(tap.update(false, true, true, 0, 0) == PhotoTap::Keep);
    tap.update(true, true, true, 10, 410);
    assert(tap.update(false, true, true, 0, 0) == PhotoTap::Discard);
    tap.update(true, true, false, 60, 20);
    tap.update(true, true, false, 60, 80);
    assert(tap.update(false, true, false, 0, 0) == PhotoTap::Block);
    assert(camera_rgb(16,128,128)==0 && camera_rgb(235,128,128)==0xffff);
    unsigned char src[] = {10,1,20,2,30,3,40,4,0,0,50,5,60,6,70,7,80,8,0,0};
    unsigned char out[16] = {};
    assert(!camera_scale(src, 17, 4, 2, 10, out, 4, 2));
    assert(!camera_scale(src, 20, 4, 2, 6, out, 4, 2));
    assert(!camera_scale(src, 20, 4, 2, 10, out, 3, 2));
    assert(camera_scale(src, 20, 4, 2, 10, out, 4, 2));
    for (int i=0;i<8;i++) assert(out[2*i]==i+1 && out[2*i+1]==10*(i+1));
    unsigned char gray[2] = {};
    camera_gray(out, 4, 2, gray, 2, 1);
    assert(gray[0]==3 && gray[1]==5);
    assert(camera_scale(src, 20, 4, 2, 10, out, 2, 2));
    assert(out[0]==2 && out[2]==3 && out[4]==6 && out[6]==7);
}
