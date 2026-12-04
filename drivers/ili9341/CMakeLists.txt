# ILI9341 SPI LCD: panel layer, scan-out engine and 60 Hz tick. Standalone (pico-sdk only).
if (NOT TARGET ili9341)
    add_library(ili9341 INTERFACE)
    target_sources(ili9341 INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/ili9341.c
        ${CMAKE_CURRENT_LIST_DIR}/ili9341_scan.c
        ${CMAKE_CURRENT_LIST_DIR}/ili9341_tick.c
    )
    target_include_directories(ili9341 INTERFACE ${CMAKE_CURRENT_LIST_DIR})
    target_link_libraries(ili9341 INTERFACE pico_stdlib hardware_spi hardware_dma hardware_irq hardware_pwm
                          hardware_sync hardware_timer)
endif()
