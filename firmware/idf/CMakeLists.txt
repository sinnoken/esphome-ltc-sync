cmake_minimum_required(VERSION 3.16)

# 共用核心（ltc_core.h、ltc_params.h）留在 components/ltc_gen，由 main/ 以相對路徑引用，
# 不複製、不用 symlink（ESPHome 從那個資料夾抓 external component）。
# version shown at boot (app description); keep equal to project_version in ltc-node.yaml
set(PROJECT_VER "v0.4.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ltc_node_idf)
