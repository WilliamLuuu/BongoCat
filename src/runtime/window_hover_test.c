#include "runtime.h"
#include <SDL3/SDL_opengl.h>

/* An asymmetric silhouette lets --ci-hover exercise the native presenter and
   pixel hit testing without requiring a particular Live2D model or animation. */
static bool present_half(BongoCatApp *app) {
    int w, h;
    if (!SDL_GL_MakeCurrent(app->window, app->gl_context) ||
        !SDL_GetWindowSizeInPixels(app->window, &w, &h)) return false;
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(app->hover.flipped ? w / 2 : 0, 0, w / 2, h);
    glClearColor(1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    if (!bongo_cat_platform_present(&app->platform, w, h)) return false;
    bongo_cat_window_schedule_hit_check(app);
    return true;
}

static bool at_position(BongoCatApp *app, SDL_Point point) {
    int x, y;
    return SDL_SyncWindow(app->window) && SDL_GetWindowPosition(app->window, &x, &y) &&
        x == point.x && y == point.y;
}

static void point_at(BongoCatApp *app, SDL_Point position, int offset, uint64_t *now) {
    bongo_cat_app_track_hover(app, position.x + offset, position.y + 20);
    bongo_cat_app_update_hover(app, ++*now);
}

static bool fade_test(BongoCatApp *app, SDL_Point home, bool pass) {
    BongoCatWindowOptions *window = &app->config.window;
    window->pass_through = pass;
    window->hover_mode = BONGO_CAT_HOVER_FADE;
    window->hover_transparency_percent = 100;
    window->opacity_percent = 80;
    bongo_cat_platform_set_opacity(&app->platform, 0.8f);
    bongo_cat_window_sync_click_through(app);
    if (!present_half(app)) return false;
    uint64_t now = SDL_GetTicksNS();
    point_at(app, home, 90, &now);
    bongo_cat_app_update_hover(app, now += 200000000ull);
    if (bongo_cat_platform_get_opacity(&app->platform) != 0.8f) return false;
    point_at(app, home, 20, &now);
    bongo_cat_app_update_hover(app, now += 60000000ull);
    float midway = bongo_cat_platform_get_opacity(&app->platform);
    bongo_cat_app_update_hover(app, now += 200000000ull);
    if (midway <= 0 || midway >= 0.8f || !app->click_through_forced_applied ||
        bongo_cat_platform_get_opacity(&app->platform) != 0 || !present_half(app)) return false;
    point_at(app, home, 21, &now);
    window->hover_transparency_percent = 60;
    bongo_cat_app_update_hover(app, now);
    bongo_cat_app_update_hover(app, now += 200000000ull);
    if (app->click_through_forced_applied != pass ||
        SDL_fabsf(bongo_cat_platform_get_opacity(&app->platform) - 0.4f) > 0.01f ||
        !present_half(app)) return false;
    point_at(app, home, -1, &now);
    bongo_cat_app_update_hover(app, now += 200000000ull);
    return bongo_cat_platform_get_opacity(&app->platform) == 0.8f && window->pass_through == pass;
}

static bool move_test(BongoCatApp *app, SDL_Rect bounds, SDL_Point home, bool pass) {
    BongoCatWindowOptions *window = &app->config.window;
    window->pass_through = pass;
    window->hover_mode = BONGO_CAT_HOVER_MOVE;
    window->hover_flip = false;
    window->hover_auto_return = true;
    bongo_cat_window_sync_click_through(app);
    bongo_cat_window_menu_action(app, BONGO_CAT_MENU_PASS_THROUGH);
    if (window->pass_through != pass || !app->click_through_forced_applied ||
        !present_half(app)) return false;
    int right = bounds.x + bounds.w - 128 - 16, bottom = bounds.y + bounds.h - 96 - 20;
    const SDL_Point targets[] = {{right, home.y}, {home.x, bottom}, {right, bottom}};
    uint64_t now = SDL_GetTicksNS();
    for (int i = 0; i < 3; ++i) {
        window->hover_position = (BongoCatHoverPosition)i;
        point_at(app, home, 20, &now);
        bongo_cat_app_update_hover(app, ++now);
        if (!at_position(app, targets[i]) || !app->click_through_forced_applied ||
            window->x != home.x || window->y != home.y) return false;
        point_at(app, home, 90, &now);
        if (!at_position(app, home)) return false;
    }
    window->hover_auto_return = false;
    window->hover_flip = true;
    point_at(app, home, 20, &now);
    if (!present_half(app)) return false;
    point_at(app, home, -1, &now);
    point_at(app, targets[2], 20, &now);
    if (!at_position(app, targets[2]) || bongo_cat_app_mirror(app) == app->config.model.mirror)
        return false;
    point_at(app, targets[2], 90, &now);
    if (!at_position(app, home) || bongo_cat_app_mirror(app) != app->config.model.mirror ||
        !present_half(app)) return false;
    point_at(app, home, 20, &now);
    if (!at_position(app, targets[2])) return false;
    window->hover_mode = pass ? BONGO_CAT_HOVER_OFF : BONGO_CAT_HOVER_FADE;
    bongo_cat_app_update_hover(app, ++now);
    return at_position(app, home) && app->click_through_forced_applied == pass &&
        window->pass_through == pass && bongo_cat_app_mirror(app) == app->config.model.mirror;
}

static bool hover_test(BongoCatApp *app) {
    BongoCatWindowOptions backup = app->config.window;
    SDL_Rect original, bounds;
    if (!SDL_GetWindowPosition(app->window, &original.x, &original.y) ||
        !SDL_GetWindowSize(app->window, &original.w, &original.h) ||
        !SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(app->window), &bounds)) return false;
    SDL_Point home = {bounds.x + 16, bounds.y + 20};
    bongo_cat_window_set_visible(app, true);
    app->config.window.hide_on_hover = false;
    bool ok = bongo_cat_window_apply_geometry(app, home.x, home.y, 100, 128, 96) &&
        at_position(app, home);
    for (int pass = 0; ok && pass <= 1; ++pass) {
        bool fade = fade_test(app, home, pass != 0);
        bool tray = !app->config.app.tray_visible || bongo_cat_tray_hover_self_test(app->tray);
        bool move = move_test(app, bounds, home, pass != 0);
        SDL_Log("Hover self-test: passThrough=%d fade=%d move=%d tray=%d", pass, fade, move, tray);
        ok = fade && move && tray;
    }
    bongo_cat_app_cancel_hover(app);
    bongo_cat_window_apply_geometry(app, original.x, original.y, backup.scale_percent,
        original.w, original.h);
    bongo_cat_window_set_visible(app, backup.visible);
    app->config.window = backup;
    bongo_cat_platform_set_opacity(&app->platform, backup.opacity_percent / 100.0f);
    bongo_cat_window_sync_click_through(app);
    bongo_cat_app_reset_pointer_tracking(app);
    return ok && SDL_SyncWindow(app->window);
}

void bongo_cat_window_hover_self_test(BongoCatApp *app) {
    if (hover_test(app)) return;
    BongoCatError error = {0};
    bongo_cat_error_set(&error, BONGO_CAT_ERROR_PLATFORM, "Hover self-test failed");
    bongo_cat_startup_ci_failure(app, &error);
}
