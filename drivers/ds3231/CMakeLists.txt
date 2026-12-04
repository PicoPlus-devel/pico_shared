if (NOT TARGET ds3231)
    add_library(ds3231 INTERFACE)
    target_sources(ds3231 INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/ds3231.c
    )
    target_include_directories(ds3231 INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}
    )
    target_link_libraries(ds3231 INTERFACE
        pico_stdlib
        hardware_i2c
    )
endif()
