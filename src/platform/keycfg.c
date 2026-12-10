/*
 * keycfg.c - keycfg.h の実装。方針はヘッダ参照。
 */
#include "keycfg.h"

#include <string.h>
#include <ctype.h>

static SDL_Keycode resolve_one(const Config *cfg, int mi, int lane)
{
    const char *name = cfg->key_bind[mi][lane];
    if (!name[0]) return SDLK_UNKNOWN;
    SDL_Keycode kc = SDL_GetKeyFromName(name);
    if (kc != SDLK_UNKNOWN) return kc;
    /* 壊れた名前は既定名で引き直す */
    const char *def = config_key_default_name(
        config_key_mode_at(mi), lane);
    if (def[0] && strcmp(def, name) != 0)
        return SDL_GetKeyFromName(def);
    return SDLK_UNKNOWN;
}

void keycfg_resolve(const Config *cfg, int key_mode,
                    SDL_Keycode out[CONFIG_KEY_LANES])
{
    for (int l = 0; l < CONFIG_KEY_LANES; l++) out[l] = SDLK_UNKNOWN;
    if (!cfg) return;
    int mi = config_key_mode_index(key_mode);
    if (mi < 0) return;
    for (int l = 0; l < CONFIG_KEY_LANES; l++)
        out[l] = resolve_one(cfg, mi, l);
}

int keycfg_lane_for_key(const Config *cfg, int key_mode, SDL_Keycode key)
{
    if (!cfg || key == SDLK_UNKNOWN) return -1;
    SDL_Keycode map[CONFIG_KEY_LANES];
    keycfg_resolve(cfg, key_mode, map);
    for (int l = 0; l < CONFIG_KEY_LANES; l++)
        if (map[l] == key) return l;
    return -1;
}

void keycfg_display_label(const char *name, char *out, int out_size)
{
    if (!out || out_size <= 0) return;
    out[0] = '\0';
    if (!name || !name[0]) return;
    const char *s = name;
    if (strcmp(name, "Left Shift") == 0 ||
        strcmp(name, "Right Shift") == 0)
        s = "SHIFT";
    int i = 0;
    for (; s[i] && i < out_size - 1; i++)
        out[i] = (char)toupper((unsigned char)s[i]);
    out[i] = '\0';
}
