cmake_minimum_required(VERSION 3.16)

# Shared core (ltc_core.h, ltc_params.h) stays in components/ltc_gen; main/ references it by relative path,
# no copies and no symlinks (ESPHome fetches the external component from that folder).
# version shown at boot (app description); keep equal to project_version in ltc-node.yaml
set(PROJECT_VER "v0.5.0-rc1")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ltc_node_idf)
