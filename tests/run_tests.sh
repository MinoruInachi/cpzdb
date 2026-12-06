#!/bin/sh
# データモデルの単体テストをホストの g++ でビルドして実行する。
set -e
cd "$(dirname "$0")"
mkdir -p build
${CXX:-g++} -std=c++17 -Wall -Wextra -O1 -g -fsanitize=address,undefined \
    -I../main/model ../main/model/*.cpp test_model.cpp -o build/test_model
./build/test_model
