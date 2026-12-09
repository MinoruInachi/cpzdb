// SPDX-License-Identifier: MIT
// SDL シミュレータ用の自動操作 (CPZDB_TEST_SCRIPT=ファイル で有効)。
//
//   key <名前> [shift|ctrl]   キーを押して離す (enter esc up down left right tab space bs del slash
//                             minus equal lbracket rbracket comma dot a〜z 0〜9 f1〜f10)
//   keys <名前> <名前>...     まとめて入れてから読ませる (長い処理の途中で後のキーが届く)
//   text <文字列>             IME の確定文字として入力
//   wait <ミリ秒>
//   shot <パス.bmp>           画面を保存
//   context <text|nav>        キーボードの入力文脈を確認してログに出す
//   quit
#pragma once

namespace cpzdb {

void test_script_start();
bool test_script_finished();

} // namespace cpzdb
