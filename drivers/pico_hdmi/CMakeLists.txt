  if (NOT TARGET pico_hdmi)
    add_library(pico_hdmi INTERFACE)
    if (PICO_RP2350 AND FRENS_LCD)
        # SPI LCD (BoardConfigs.cmake FRENS_LCD): the same hstx.h / video_output.h API, implemented
        # by drivers/pico_lcd on drivers/ili9341. hstx_packet.c stays for code that encodes
        # HDMI packets itself.
        add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../ili9341 ${CMAKE_CURRENT_BINARY_DIR}/ili9341)
        target_sources(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}/hstx_pace.c
                    ${CMAKE_CURRENT_LIST_DIR}/side_bezel.c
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
                    ${CMAKE_CURRENT_LIST_DIR}/side_bezel.c
            )
        target_include_directories(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}
            )
        target_link_libraries(pico_hdmi INTERFACE pico_stdlib hardware_spi hardware_i2c hardware_pwm hardware_adc hardware_pio hardware_dma)
    elseif (FRENS_LCD)
        # SPI LCD on an RP2040 (FRENS_LCD_LINES in frens_display.h): the line engine of
        # drivers/pico_lcd on the panel layer of drivers/ili9341 (not its scan engine, which needs
        # a framebuffer). No HDMI API: apps reach the display through frens_video.h.
        target_sources(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}/../pico_lcd/lcd_lines.c
                    ${CMAKE_CURRENT_LIST_DIR}/../ili9341/ili9341.c
            )
        target_include_directories(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}
                    ${CMAKE_CURRENT_LIST_DIR}/../pico_lcd
                    ${CMAKE_CURRENT_LIST_DIR}/../ili9341
            )
        target_compile_definitions(pico_hdmi INTERFACE PICO_HDMI_DUMMY=1 PICO_HDMI_DISABLED=1)
        target_link_libraries(pico_hdmi INTERFACE pico_stdlib hardware_spi hardware_dma hardware_pwm hardware_sync)
        if (LCD_ILI9488_SR)
            # The Pico-Eval-Board's ILI9488 behind its shift-register bridge (HW_CONFIG 22)
            target_sources(pico_hdmi INTERFACE ${CMAKE_CURRENT_LIST_DIR}/../ili9488/ili9488_sr.c)
            target_include_directories(pico_hdmi INTERFACE ${CMAKE_CURRENT_LIST_DIR}/../ili9488)
            pico_generate_pio_header(pico_hdmi ${CMAKE_CURRENT_LIST_DIR}/../ili9488/ili9488_sr.pio)
            target_link_libraries(pico_hdmi INTERFACE hardware_pio hardware_clocks)
        endif()
    else()
          target_include_directories(pico_hdmi INTERFACE
                    ${CMAKE_CURRENT_LIST_DIR}
            )
       target_compile_definitions(pico_hdmi INTERFACE PICO_HDMI_DUMMY=1 PICO_HDMI_DISABLED=1)
        # If you add stub headers later, expose them here:
    endif()
endif()
