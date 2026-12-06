# SPDX-License-Identifier: MIT
#
# cpzdb - HP 200LX 風カード型データベース for M5Stack CardputerZero
#
# CardputerZero launcher リポジトリ (https://github.com/CardputerZero/launcher)
# の SDK / ext_components を利用してビルドする。場所は環境変数
# CPZDB_LAUNCHER_ROOT で指定する (既定: ../launcher)。
#
#   # SDL2 シミュレータ
#   CONFIG_DEFAULT_FILE=linux_sdl2_config_defaults.mk scons -j8
#   # デバイス向けクロスビルド
#   CONFIG_DEFAULT_FILE=linux_cross_cp0_config_defaults.mk scons -j8

from pathlib import Path
import builtins
import os
import platform

# SDK の SConstruct_tool.py は Path を注釈に使うが import していないため、
# 各コンポーネントの SConscript からも見えるよう builtins に置いておく。
builtins.Path = Path

local_path = Path(os.getcwd())
launcher_root = Path(os.environ.get("CPZDB_LAUNCHER_ROOT",
                                    str(local_path.parent / "launcher"))).resolve()
sdk_path = launcher_root / "SDK"
if not (sdk_path / "tools" / "scons" / "project.py").exists():
    raise SystemExit(f"launcher SDK not found: {sdk_path} (set CPZDB_LAUNCHER_ROOT)")

version_file = launcher_root / "ext_components" / "cp0_lvgl" / "sdk_version.txt"
version = version_file.read_text(encoding="utf-8").strip()
static_lib_path = sdk_path / "github_source" / f"static_lib_{version}"

if os.environ.get("CONFIG_DEFAULT_FILE") is None:
    if platform.machine() == "x86_64":
        os.environ["CONFIG_DEFAULT_FILE"] = "linux_sdl2_config_defaults.mk"
    else:
        os.environ["CONFIG_DEFAULT_FILE"] = "config_defaults.mk"

# SDK は global_config.mk が無いときだけ Kconfig を再生成するので、
# 設定ファイルを切り替えたら生成物を消しておく。
selected_config_path = Path(os.environ["CONFIG_DEFAULT_FILE"]).resolve()
os.environ["CONFIG_DEFAULT_FILE"] = str(selected_config_path)
selected_config = str(selected_config_path) + "\n" + selected_config_path.read_text()
config_selection_path = Path("build") / "config" / "selected-defaults.txt"
previous_config = config_selection_path.read_text() if config_selection_path.exists() else ""
if previous_config != selected_config:
    for generated_name in ("global_config.mk", "global_config.h", "lvgl_config.h"):
        generated_path = Path("build") / "config" / generated_name
        if generated_path.exists():
            generated_path.unlink()
    config_selection_path.parent.mkdir(parents=True, exist_ok=True)
    config_selection_path.write_text(selected_config)

cross_package_enabled = "cross" in selected_config_path.name
config_tmp_path = Path("build") / "config" / "config_tmp.mk"
if cross_package_enabled:
    sysroot_path_str = static_lib_path.as_posix().replace('"', r'\"')
    config_tmp_content = f'CONFIG_TOOLCHAIN_SYSROOT="{sysroot_path_str}"\n'
    if not config_tmp_path.exists() or config_tmp_path.read_text() != config_tmp_content:
        config_tmp_path.parent.mkdir(parents=True, exist_ok=True)
        config_tmp_path.write_text(config_tmp_content)
elif config_tmp_path.exists():
    config_tmp_path.unlink()

os.environ["SDK_PATH"] = str(sdk_path)
os.environ["EXT_COMPONENTS_PATH"] = str(launcher_root / "ext_components")

env = SConscript(
    str(sdk_path / "tools" / "scons" / "project.py"),
    variant_dir=os.getcwd(),
    duplicate=0,
)

if cross_package_enabled:
    tools = {}
    exec(Path(env["PROJECT_TOOL_S"]).read_text(), tools)
    tools["ensure_static_lib_version"](
        f"https://github.com/CardputerZero/launcher/releases/download/{version}/sdk_bsp.tar.gz",
        version,
        static_lib_path / "version",
    )
