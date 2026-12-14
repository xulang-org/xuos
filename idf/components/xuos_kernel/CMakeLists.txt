idf_build_get_property(non_os_build NON_OS_BUILD)
if(non_os_build)
    idf_component_register()
    return()
endif()

idf_component_register(
    SRCS "xuos_kernel_c.c" "xuos_kstack.S"
    INCLUDE_DIRS "include"
    LDFRAGMENTS "linker.lf"
    REQUIRES esp_timer
    PRIV_REQUIRES esp_system esp_hw_support hal soc
)

get_filename_component(XUOS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(DEFINED ENV{ZB_XU_ROOT} AND NOT "$ENV{ZB_XU_ROOT}" STREQUAL "")
    get_filename_component(XU_REPO "$ENV{ZB_XU_ROOT}" ABSOLUTE)
elseif(EXISTS "${XUOS_ROOT}/../xu/bin/xu")
    get_filename_component(XU_REPO "${XUOS_ROOT}/../xu" ABSOLUTE)
else()
    get_filename_component(XU_REPO "${XUOS_ROOT}/../xu" ABSOLUTE)
endif()

set(XU_BIN "${XU_REPO}/bin/xu")
file(GLOB XU_KERNEL_SRCS CONFIGURE_DEPENDS "${XUOS_ROOT}/xkernel/*.xu")
set(XUOS_BRIDGE_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/xuos_idf_bridge.xu"
    "${XUOS_ROOT}/arch/embedded/hal.xu"
    ${XU_KERNEL_SRCS}
)

set(XUOS_RAW_OBJ "${CMAKE_CURRENT_BINARY_DIR}/xuos_kernel_raw.o")
set(XUOS_OBJ "${CMAKE_CURRENT_BINARY_DIR}/xuos_kernel.o")

add_custom_command(
    OUTPUT "${XUOS_RAW_OBJ}"
    COMMAND "${CMAKE_COMMAND}" -E env "XUPATH=${XU_REPO}/src" "XU_ROOT=${XU_REPO}" "XU_STDLIB_ROOT=${XU_REPO}/src"
        "${XU_BIN}" build --profile=freestanding --target esp32p4 --allow-int64-pairs --emit-obj
        -o "${XUOS_RAW_OBJ}" ${XUOS_BRIDGE_SRCS}
    WORKING_DIRECTORY "${XUOS_ROOT}"
    DEPENDS ${XUOS_BRIDGE_SRCS} "${XU_BIN}"
    COMMENT "Compiling XuOS xkernel + ESP-IDF bridge to ${XUOS_RAW_OBJ}"
    VERBATIM
)

add_custom_command(
    OUTPUT "${XUOS_OBJ}"
    COMMAND riscv32-esp-elf-objcopy
        --redefine-sym xu_rt_init=xuos_k_rt_init
        --redefine-sym xu_rt_init_sized=xuos_k_rt_init_sized
        --redefine-sym _rt_bare_heap_live=_xuos_k_bare_heap_live
        --redefine-sym _rt_bare_heap_peak=_xuos_k_bare_heap_peak
        --redefine-sym _rt_bare_heap_allocs=_xuos_k_bare_heap_allocs
        --redefine-sym _rt_bare_heap_frees=_xuos_k_bare_heap_frees
        --redefine-sym _rt_bare_heap_error=_xuos_k_bare_heap_error
        "${XUOS_RAW_OBJ}" "${XUOS_OBJ}"
    DEPENDS "${XUOS_RAW_OBJ}"
    COMMENT "Isolating XuOS kernel runtime symbols -> ${XUOS_OBJ}"
    VERBATIM
)

set_source_files_properties("${XUOS_OBJ}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
target_sources(${COMPONENT_LIB} PRIVATE "${XUOS_OBJ}")
