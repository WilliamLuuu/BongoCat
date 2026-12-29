#include "runtime.h"

#define FADE_DURATION_NS 140000000ull

bool bongo_cat_app_mirror(const BongoCatApp *app) {
    return app->config.model.mirror != app->hover.flipped;
}

static void set_flip(BongoCatApp *app, bool flip) {
    if (app->hover.flipped == flip) return;
    app->hover.flipped = flip;
    app->hover_frame_ready = false;
    app->model_pointer_anchor_ready = false;
    app->dirty = true;
}

static bool move_to(BongoCatApp *app, int x, int y) {
    /* Do not sample or persist the old coordinates while a window manager
       is still handling a queued move. */
    if (!SDL_SetWindowPosition(app->window, x, y) || !SDL_SyncWindow(app->window)) return false;
    app->model_pointer_anchor_ready = false;
    app->dirty = true;
    return true;
}

void bongo_cat_app_cancel_hover(BongoCatApp *app) {
    if (app->hover.moved) {
        move_to(app, app->hover.home_x, app->hover.home_y);
        set_flip(app, false);
    }
    if (app->hover_fading) {
        bongo_cat_platform_set_opacity(&app->platform,
            app->config.window.opacity_percent / 100.0f);
        app->hover_fading = false;
    }
    app->hover = (BongoCatHover){0};
}

static void fade(BongoCatApp *app, uint64_t now) {
    BongoCatHover *hover = &app->hover;
    const BongoCatWindowOptions *window = &app->config.window;
    float normal = window->opacity_percent / 100.0f;
    float target = hover->hit ? SDL_min(normal,
        (100.0f - window->hover_transparency_percent) / 100.0f) : normal;
    if (!app->hover_fading && target == normal) return;
    if (!app->hover_fading || target != hover->fade_to) {
        hover->fade_from = bongo_cat_platform_get_opacity(&app->platform);
        hover->fade_to = target;
        hover->fade_start_ns = now;
        app->hover_fading = true;
    }
    if (!hover->fade_start_ns) return;
    uint64_t elapsed = now - hover->fade_start_ns;
    if (elapsed >= FADE_DURATION_NS) {
        hover->fade_start_ns = 0;
        app->hover_fading = target != normal;
    } else {
        float t = (float)elapsed / (float)FADE_DURATION_NS;
        t = t * t * (3.0f - 2.0f * t);
        target = hover->fade_from + (target - hover->fade_from) * t;
    }
    if (target != bongo_cat_platform_get_opacity(&app->platform)) {
        bongo_cat_platform_set_opacity(&app->platform, target);
        bongo_cat_window_sync_click_through(app);
    }
}

static SDL_Point reflected_position(SDL_Rect window, SDL_Rect bounds,
    BongoCatHoverPosition position) {
    int left = bounds.x, top = bounds.y;
    int right = left + SDL_max(0, bounds.w - window.w);
    int bottom = top + SDL_max(0, bounds.h - window.h);
    int x = position == BONGO_CAT_HOVER_UP_DOWN ? window.x :
        SDL_clamp(left + (right - window.x), left, right);
    int y = position == BONGO_CAT_HOVER_LEFT_RIGHT ? window.y :
        SDL_clamp(top + (bottom - window.y), top, bottom);
    return (SDL_Point){x, y};
}

/* The presented frame is still readable at zero window opacity. While away,
   map the original silhouette into that frame, undoing only the temporary flip. */
static bool hit_at(BongoCatApp *app, SDL_Rect rect, bool reflected) {
    double x = app->pointer_x - rect.x, y = app->pointer_y - rect.y;
    if (x < 0 || y < 0 || x >= rect.w || y >= rect.h) return false;
    if (reflected) x = rect.w - 1 - (int)x;
    return bongo_cat_window_visible_at_pointer(app, (float)x, (float)y);
}

static void swap_position(BongoCatApp *app, SDL_Rect rect) {
    BongoCatHover *hover = &app->hover;
    const BongoCatWindowOptions *window = &app->config.window;
    SDL_Point next = {hover->home_x, hover->home_y};
    if (!hover->moved) {
        SDL_DisplayID display = SDL_GetDisplayForWindow(app->window);
        SDL_Rect bounds;
        if (!SDL_GetDisplayUsableBounds(display, &bounds) &&
            !SDL_GetDisplayBounds(display, &bounds)) return;
        next = reflected_position(rect, bounds, window->hover_position);
        hover->display = display;
        hover->home_x = rect.x;
        hover->home_y = rect.y;
    }
    if (next.x == rect.x && next.y == rect.y) return;
    bongo_cat_window_cancel_wheel_animation(app);
    if (!move_to(app, next.x, next.y)) return;
    hover->moved = !hover->moved;
    hover->position = window->hover_position;
    if (!window->hover_auto_return) {
        /* Overlapping destinations must be left before another entry counts. */
        rect.x = next.x;
        rect.y = next.y;
        hover->hit = hit_at(app, rect, window->hover_flip);
    }
    set_flip(app, hover->moved && window->hover_flip);
}

static void sample_pointer(BongoCatApp *app) {
    BongoCatHover *hover = &app->hover;
    SDL_Rect rect;
    if (!SDL_GetWindowSize(app->window, &rect.w, &rect.h) ||
        !SDL_GetWindowPosition(app->window, &rect.x, &rect.y)) return;
    bool origin = hover->moved && app->config.window.hover_auto_return;
    if (origin) {
        rect.x = hover->home_x;
        rect.y = hover->home_y;
    }
    bool hit = hit_at(app, rect, origin && hover->flipped);
    bool entered = hit && !hover->hit;
    hover->hit = hit;
    hover->pending = false;
    if (hover->mode == BONGO_CAT_HOVER_MOVE && (origin ? !hit : entered)) {
        if (origin) bongo_cat_app_cancel_hover(app);
        else swap_position(app, rect);
    }
}

void bongo_cat_app_update_hover(BongoCatApp *app, uint64_t now) {
    const BongoCatWindowOptions *window = &app->config.window;
    BongoCatHover *hover = &app->hover;
    BongoCatHoverMode mode = window->visible && !app->window_minimized &&
        !app->window_drag_active && !app->resize_gesture ? window->hover_mode : BONGO_CAT_HOVER_OFF;
    if (hover->mode != mode || (hover->moved && hover->position != window->hover_position)) {
        bongo_cat_app_cancel_hover(app);
        hover->mode = mode;
        hover->pending = true;
        bongo_cat_window_sync_click_through(app);
    }
    if (mode == BONGO_CAT_HOVER_OFF) {
        if (window->hover_mode == BONGO_CAT_HOVER_OFF && window->hide_on_hover &&
            app->hover_inside && !app->hover_hidden && app->hover_deadline_ns &&
            now >= app->hover_deadline_ns) {
            bongo_cat_platform_set_opacity(&app->platform, 0.0f);
            app->hover_hidden = true;
            bongo_cat_window_sync_click_through(app);
        }
        return;
    }
    if (app->hover_hidden) {
        app->hover_hidden = false;
        bongo_cat_platform_set_opacity(&app->platform, window->opacity_percent / 100.0f);
        bongo_cat_window_sync_click_through(app);
    }
    if (hover->auto_return != window->hover_auto_return) {
        hover->auto_return = window->hover_auto_return;
        hover->pending = true;
    }
    if (hover->pending && app->pointer_known && app->hover_frame_ready) sample_pointer(app);
    if (hover->moved) set_flip(app, window->hover_flip);
    if (mode == BONGO_CAT_HOVER_FADE) fade(app, now);
}
