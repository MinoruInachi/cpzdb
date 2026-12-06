// SPDX-License-Identifier: MIT
// cpzdb - HP 200LX 風カード型データベース for M5Stack CardputerZero
#include "app.hpp"
#include "cp0_lvgl_app_runner.hpp"
#include "global_config.h"

#ifdef CONFIG_V9_5_LV_USE_SDL
#include "test_script.hpp"
#endif

#include <csignal>

namespace {
volatile std::sig_atomic_t g_signal_quit = 0;
void on_signal(int) { g_signal_quit = 1; }
} // namespace

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    Cp0LvglAppHooks hooks;
    hooks.should_quit = [] {
        return g_signal_quit != 0 || cpzdb::DbApp::quit_requested()
#ifdef CONFIG_V9_5_LV_USE_SDL
               || cpzdb::test_script_finished()
#endif
            ;
    };
#ifdef CONFIG_V9_5_LV_USE_SDL
    hooks.after_page_init = [](AppPageRoot &) { cpzdb::test_script_start(); };
#endif
    return cp0_lvgl_run_app<cpzdb::DbApp>(std::move(hooks));
}
