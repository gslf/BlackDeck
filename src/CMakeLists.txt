# ESP-IDF "main" component: every source under src/ except the desktop HAL
# (hal/sim). Headers are included relative to src/, e.g. #include "core/bd.h".
file(GLOB_RECURSE BD_SRCS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
list(FILTER BD_SRCS EXCLUDE REGEX "/hal/sim/")
idf_component_register(SRCS ${BD_SRCS} INCLUDE_DIRS ".")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wno-unused-function -Wno-format-truncation -Wno-format -Wno-missing-field-initializers -Wno-sign-compare -Wno-unused-parameter)
