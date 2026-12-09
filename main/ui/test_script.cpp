// SPDX-License-Identifier: MIT
#include "global_config.h"

#ifdef CONFIG_V9_5_LV_USE_SDL

#include "test_script.hpp"

#include "input_keys.h"
#include "keyboard_input.h"
#include "lvgl/lvgl.h"
#include "lvgl/src/drivers/sdl/lv_sdl_window.h"

#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace cpzdb {

namespace {

std::vector<std::string> g_lines;
size_t g_pos = 0;
uint32_t g_wait_until = 0;
bool g_finished = false;

uint32_t key_code(const std::string &name)
{
    static const std::map<std::string, uint32_t> keys = {
        {"enter", KEY_ENTER}, {"esc", KEY_ESC}, {"up", KEY_UP}, {"down", KEY_DOWN},
        {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"tab", KEY_TAB}, {"space", KEY_SPACE},
        {"bs", KEY_BACKSPACE}, {"del", KEY_DELETE}, {"slash", KEY_SLASH},
        {"minus", KEY_MINUS}, {"equal", KEY_EQUAL}, {"lbracket", KEY_LEFTBRACE}, {"rbracket", KEY_RIGHTBRACE},
        {"comma", KEY_COMMA}, {"dot", KEY_DOT}, {"sysrq", KEY_SYSRQ},
        {"a", KEY_A}, {"b", KEY_B}, {"c", KEY_C}, {"d", KEY_D}, {"e", KEY_E}, {"f", KEY_F},
        {"g", KEY_G}, {"h", KEY_H}, {"i", KEY_I}, {"j", KEY_J}, {"k", KEY_K}, {"l", KEY_L},
        {"m", KEY_M}, {"n", KEY_N}, {"o", KEY_O}, {"p", KEY_P}, {"q", KEY_Q}, {"r", KEY_R},
        {"s", KEY_S}, {"t", KEY_T}, {"u", KEY_U}, {"v", KEY_V}, {"w", KEY_W}, {"x", KEY_X},
        {"y", KEY_Y}, {"z", KEY_Z},
        {"0", KEY_0}, {"1", KEY_1}, {"2", KEY_2}, {"3", KEY_3}, {"4", KEY_4},
        {"5", KEY_5}, {"6", KEY_6}, {"7", KEY_7}, {"8", KEY_8}, {"9", KEY_9},
        {"f1", KEY_F1}, {"f2", KEY_F2}, {"f3", KEY_F3}, {"f4", KEY_F4}, {"f5", KEY_F5},
        {"f6", KEY_F6}, {"f7", KEY_F7}, {"f8", KEY_F8}, {"f9", KEY_F9}, {"f10", KEY_F10},
    };
    auto it = keys.find(name);
    return it == keys.end() ? 0 : it->second;
}

void send_text(const std::string &text)
{
    // IME の確定文字と同じ形 (key_code 0, PRESSED) で 1 文字ずつ送る
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        key_item item{};
        item.key_state = KBD_KEY_PRESSED;
        item.input_context = cp0_keyboard_get_input_context();
        std::memcpy(item.utf8, text.data() + i, std::min(len, sizeof(item.utf8) - 1));
        lv_obj_send_event(lv_screen_active(), static_cast<lv_event_code_t>(LV_EVENT_KEYBOARD), &item);
        i += len;
    }
}

bool save_shot(const std::string &path)
{
    lv_display_t *disp = lv_display_get_default();
    if (!disp) return false;
    lv_refr_now(disp);
    auto *renderer = static_cast<SDL_Renderer *>(lv_sdl_window_get_renderer(disp));
    if (!renderer) return false;
    int w = 0, h = 0;
    if (SDL_GetRendererOutputSize(renderer, &w, &h) != 0) return false;
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return false;
    const bool ok = SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, surface->pixels,
                                         surface->pitch) == 0 &&
                    SDL_SaveBMP(surface, path.c_str()) == 0;
    SDL_FreeSurface(surface);
    std::printf("[cpzdb test] shot %s %s\n", path.c_str(), ok ? "ok" : SDL_GetError());
    return ok;
}

void step(lv_timer_t *)
{
    const uint32_t now = lv_tick_get();
    while (!g_finished && g_pos < g_lines.size()) {
        if (now < g_wait_until) return;
        std::istringstream in(g_lines[g_pos++]);
        std::string cmd;
        in >> cmd;
        if (cmd.empty() || cmd[0] == '#') continue;
        if (cmd == "keys") {
            // 複数のキーをまとめて入れてから読ませる。先のキーで始まった長い処理の途中で
            // 後のキーが読まれる (Esc での中断の確認用)。
            std::string name;
            while (in >> name) {
                const uint32_t code = key_code(name);
                if (!code) std::printf("[cpzdb test] unknown key %s\n", name.c_str());
                cp0_keyboard_inject(code, KBD_KEY_PRESSED, 0);
                cp0_keyboard_inject(code, KBD_KEY_RELEASED, 0);
            }
            for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev; indev = lv_indev_get_next(indev))
                if (lv_indev_get_type(indev) == LV_INDEV_TYPE_KEYPAD)
                    for (int i = 0; i < 8; ++i) lv_indev_read(indev);
            g_wait_until = now + 80;
            return;
        }
        if (cmd == "key") {
            std::string name, mod;
            in >> name >> mod;
            const uint32_t code = key_code(name);
            const uint32_t mods = mod == "shift" ? KBD_MOD_SHIFT : mod == "ctrl" ? KBD_MOD_CTRL : 0;
            if (!code) std::printf("[cpzdb test] unknown key %s\n", name.c_str());
            cp0_keyboard_inject(code, KBD_KEY_PRESSED, mods);
            cp0_keyboard_inject(code, KBD_KEY_RELEASED, mods);
            // SDL のキーパッドはイベント駆動なので、注入したキーを読ませる
            for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev; indev = lv_indev_get_next(indev))
                if (lv_indev_get_type(indev) == LV_INDEV_TYPE_KEYPAD)
                    for (int i = 0; i < 4; ++i) lv_indev_read(indev);
            g_wait_until = now + 80;
            return;
        }
        if (cmd == "text") {
            std::string rest;
            std::getline(in, rest);
            if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            send_text(rest);
            continue;
        }
        if (cmd == "wait") {
            int ms = 0;
            in >> ms;
            g_wait_until = now + static_cast<uint32_t>(ms);
            return;
        }
        if (cmd == "shot") {
            std::string path;
            in >> path;
            save_shot(path);
            continue;
        }
        if (cmd == "context") {
            std::string expect;
            in >> expect;
            const char *actual = cp0_keyboard_get_input_context() == KBD_INPUT_CONTEXT_TEXT ? "text" : "nav";
            std::printf("[cpzdb test] context %s (expect %s) %s\n", actual, expect.c_str(),
                        expect == actual ? "OK" : "NG");
            continue;
        }
        if (cmd == "quit") {
            g_finished = true;
            return;
        }
        std::printf("[cpzdb test] unknown command %s\n", cmd.c_str());
    }
    if (g_pos >= g_lines.size()) g_finished = true;
}

} // namespace

void test_script_start()
{
    const char *path = std::getenv("CPZDB_TEST_SCRIPT");
    if (!path || !*path) return;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) g_lines.push_back(line);
    g_wait_until = lv_tick_get() + 300;
    lv_timer_create(step, 20, nullptr);
}

bool test_script_finished()
{
    return g_finished;
}

} // namespace cpzdb

#endif // CONFIG_V9_5_LV_USE_SDL
