  if (NOT TARGET pico_hdmi)
    add_library(pico_hdmi INTERFACE)
    if (PICO_RP2350 AND FRENS_LCD)
        # SPI LCD (BoardConfigs.cmake FRENS_LCD): the same hstx.h / video_output.h API, implemented
        # by drivers/pico_lcd on drivers/ili9341. hstx_packet.c stays for code that encodes
        # HDMI packets itself.
        add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../ili9341 ${CMAKE_CURRENT_BINARY_DIR}/ili9341)
        target_sources(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}/hstx_pace.c
                    ${CMAKE_CURRENT_LIST_DIR}/hstx_packet.c
                    ${CMAKE_CURRENT_LIST_DIR}/../pico_lcd/lcd_video.c
                    ${CMAKE_CURRENT_LIST_DIR}/../pico_lcd/lcd_audio.c
            )
        target_include_directories(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}
                    ${CMAKE_CURRENT_LIST_DIR}/../pico_lcd
            )
        target_link_libraries(pico_hdmi INTERFACE ili9341 pico_stdlib pico_multicore hardware_spi hardware_i2c hardware_pwm hardware_adc hardware_pio hardware_dma)
    elseif (PICO_RP2350)
        target_sources(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}/video_output.c
                    ${CMAKE_CURRENT_LIST_DIR}/hstx_packet.c
                    ${CMAKE_CURRENT_LIST_DIR}/hstx_data_island_queue.c
                    ${CMAKE_CURRENT_LIST_DIR}/hstx.c
                    ${CMAKE_CURRENT_LIST_DIR}/hstx_pace.c
            )
        target_include_directories(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}
            )
        target_link_libraries(pico_hdmi INTERFACE pico_stdlib hardware_spi hardware_i2c hardware_pwm hardware_adc hardware_pio hardware_dma)
    else()
          target_include_directories(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}
            )
       target_compile_definitions(pico_hdmi INTERFACE PICO_HDMI_DUMMY=1 PICO_HDMI_DISABLED=1)
        # If you add stub headers later, expose them here:
    endif()
endif()
