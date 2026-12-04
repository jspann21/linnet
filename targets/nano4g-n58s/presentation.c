/* Target-specific display and orientation settings. */
#include "services/display/preferences.h"
#include "services/display/settings.h"
#include "hal/s5l8720/input.h"
#ifdef LINNET_IMAGE_OS
extern bool ln_n58_display_viewport(uint32_t *,uint32_t *,uint32_t *);
extern bool ln_n58_display_canvas_commit(uint32_t);
bool ln_ui_viewport_request(uint32_t *width,uint32_t *height,uint32_t *revision){
    return ln_n58_display_viewport(width,height,revision);
}
bool ln_ui_viewport_commit(uint32_t revision){return ln_n58_display_canvas_commit(revision);}
extern void ln_about_emblem(const struct ln_ui_canvas_context *);
extern void ln_games_draw(const struct ln_ui_canvas_context *) __attribute__((weak));
extern bool ln_games_landscape_active(void) __attribute__((weak));
bool ln_ui_canvas_rotatable(ln_ui_canvas_fn canvas){
    return canvas==ln_about_emblem||
           (canvas==ln_games_draw&&ln_games_landscape_active&&ln_games_landscape_active());
}
bool ln_preferences_rotation_supported(void){return true;}
const char *ln_preferences_rotation_label(void){
    struct ln_n58_orientation_state state;ln_n58_input_orientation_snapshot(&state);
    return state.locked?"Rotation: Locked":"Rotation: Auto";
}
bool ln_preferences_rotation_toggle(void){
    struct ln_n58_orientation_state state;ln_n58_input_orientation_snapshot(&state);
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    if(!ln_preferences_editable())return false;
    ln_display_rotation_set(!state.locked);
#else
    ln_n58_input_rotation_lock(!state.locked);
#endif
    return true;
}
#endif
