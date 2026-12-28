get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(COMMON "${ROOT}/commons")
set(DEVICE "${ROOT}/flavours/${FLAVOUR}")
file(GLOB_RECURSE BD_SRCS "${COMMON}/core/*.c" "${COMMON}/mesh/*.c" "${COMMON}/vm/*.c"
                          "${COMMON}/hal/esp/*.c" "${COMMON}/modules/*.c" "${DEVICE}/app/*.c")
file(GLOB BOARD_SRCS "${BOARD_DIR}/*.c")
idf_component_register(SRCS ${BD_SRCS} ${BOARD_SRCS} INCLUDE_DIRS "${COMMON}" "${DEVICE}" "${ROOT}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE BD_TARGET_ESP=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wno-unused-function -Wno-format-truncation -Wno-format -Wno-missing-field-initializers -Wno-sign-compare -Wno-unused-parameter)
