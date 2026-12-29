#include "remote_display.h"
#include "lvgl.h"
#include <string.h>

static lv_font_t *fonts[4];
static lv_obj_t *objects[REMOTE_ELEMENTS];
static remote_scene_t shown;

static lv_font_t *load_font(remote_font_t input)
{
    if (!input.bytes || !input.size) return NULL;
    lv_binfont_dsc_t d = {
        .buffer = input.bytes, .buffer_size = input.size, .dynamic_glyph_load = true,
    };
    return lv_binfont_create_ex(&d);
}

bool remote_display_init(remote_font_t small, remote_font_t label, remote_font_t digits)
{
    fonts[SMALL] = load_font(small);
    fonts[LABEL] = load_font(label);
    fonts[DIGITS] = load_font(digits);
    if (!fonts[SMALL] || !fonts[LABEL] || !fonts[DIGITS]) return false;
    lv_obj_t *root = lv_screen_active();
    lv_obj_remove_style_all(root);
    lv_obj_set_style_bg_color(root, lv_color_hex(0x010203), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(root, false);
    /* Reuse a fixed set of label/box objects. No widget creation in the
     * timer or the pulse loop. Text storage belongs to the retained scene. */
    for (unsigned i = 0; i < REMOTE_ELEMENTS; ++i) {
        lv_obj_t *obj = objects[i] = lv_label_create(root);
        if (!obj) return false;
        lv_obj_remove_style_all(obj);
        lv_obj_set_hidden(obj, true);
        lv_label_set_long_mode(obj, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_border_side(obj, LV_BORDER_SIDE_FULL, 0);
    }
    return true;
}

static void draw(lv_obj_t *o, const remote_element_t *e)
{
    lv_color_t color = lv_color_hex(e->color);
    lv_obj_set_style_border_width(o, e->border, 0);
    lv_obj_set_style_radius(o, e->radius, 0);
    if (e->kind == BOX) {
        lv_label_set_text_static(o, "");
        lv_obj_set_pos(o, e->x, e->y);
        lv_obj_set_size(o, e->w, e->h);
        lv_obj_set_style_bg_opa(o, e->border ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(o, color, 0);
        lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o, color, 0);
    } else {
        const lv_font_t *font = fonts[e->kind];
        lv_point_t size;
        lv_text_get_size(&size, e->text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (e->kind == LABEL && size.x > e->w - 8) font = fonts[SMALL];
        int32_t height = lv_font_get_line_height(font);
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(o, color, 0);
        lv_obj_set_style_text_font(o, font, 0);
        lv_obj_set_pos(o, e->x, e->y + (e->h - height) / 2);
        lv_obj_set_size(o, e->w, height);
        lv_label_set_text_static(o, e->text);
    }
}

void remote_display_render(const remote_scene_t *scene)
{
    for (unsigned i = scene->count; i < shown.count; ++i) lv_obj_set_hidden(objects[i], true);
    for (unsigned i = 0; i < scene->count; ++i) {
        remote_element_t *e = &shown.elements[i];
        if (i < shown.count && !memcmp(e, &scene->elements[i], sizeof(*e))) continue;
        *e = scene->elements[i];
        draw(objects[i], e);
        if (i >= shown.count) lv_obj_set_hidden(objects[i], false);
    }
    shown.count = scene->count;
}
