idf_build_get_property(non_os_build NON_OS_BUILD)
if(non_os_build)
    idf_component_register()
    return()
endif()

set(IDF_FREERTOS_DIR "$ENV{IDF_PATH}/components/freertos")

set(srcs
    "${IDF_FREERTOS_DIR}/heap_idf.c"
    "${IDF_FREERTOS_DIR}/app_startup.c"
    "${IDF_FREERTOS_DIR}/port_common.c"
    "${IDF_FREERTOS_DIR}/port_systick.c"
    "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/list.c"
    "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/portable/riscv/port.c"
    "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/portable/riscv/portasm.S"
    "${IDF_FREERTOS_DIR}/esp_additions/idf_additions_event_groups.c"
    "${IDF_FREERTOS_DIR}/esp_additions/idf_additions.c"
    "xuos_tasks.c"
    "xuos_queue.c"
    "xuos_event_groups.c"
    "xuos_timers.c"
    "xuos_stream_buffer.c"
    "xuos_port_wrap.c"
)

set(include_dirs
    "${IDF_FREERTOS_DIR}/config/include"
    "${IDF_FREERTOS_DIR}/config/include/freertos"
    "${IDF_FREERTOS_DIR}/config/riscv/include"
    "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/include"
    "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/portable/riscv/include"
    "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/portable/riscv/include/freertos"
    "${IDF_FREERTOS_DIR}/esp_additions/include"
)

set(private_include_dirs
    "${CMAKE_CURRENT_LIST_DIR}"
    "${IDF_FREERTOS_DIR}"
    "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/include/freertos"
    "${IDF_FREERTOS_DIR}/esp_additions"
)

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS ${include_dirs}
    PRIV_INCLUDE_DIRS ${private_include_dirs}
    LDFRAGMENTS "linker.lf"
    REQUIRES xuos_kernel
    PRIV_REQUIRES esp_hal_systimer
)

idf_component_set_property(freertos ORIG_INCLUDE_PATH "${IDF_FREERTOS_DIR}/FreeRTOS-Kernel/include/freertos/")

if(CONFIG_FREERTOS_DEBUG_OCDAWARE)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--undefined=FreeRTOS_openocd_params")
endif()

target_link_libraries(${COMPONENT_LIB} INTERFACE "-u app_main" "-Wl,--wrap=vPortTaskPinToCore")

if(CONFIG_ESP_TRACE_ENABLE)
    idf_component_optional_requires(PUBLIC esp_trace)
endif()
if(CONFIG_ESP_SYSTEM_GDBSTUB_RUNTIME)
    idf_component_optional_requires(PRIVATE esp_gdbstub)
endif()
if(CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER)
    idf_component_optional_requires(PUBLIC esp_timer)
endif()
if(CONFIG_SPIRAM)
    idf_component_optional_requires(PRIVATE esp_psram)
endif()
if(CONFIG_PM_TRACE)
    idf_component_optional_requires(PRIVATE esp_pm)
endif()
