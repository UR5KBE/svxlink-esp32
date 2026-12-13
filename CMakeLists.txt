cmake_minimum_required(VERSION 3.16)

set(PARTITION_TABLE_CUSTOM_FILENAME "partitions.csv")
set(PARTITION_TABLE_CUSTOM_PARTITION_TABLE 1)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(svxlink_esp32)
