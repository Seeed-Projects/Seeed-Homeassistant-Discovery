cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS "../../components/c5_ha_idf" "../../components/c5_espnow_proto")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(xiao_c5_espnow_5g_bridge)
