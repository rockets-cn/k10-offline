idf_component_register(
    SRCS "main.c" "k10_faq.c" "k10_board.c" "k10_lcd.c" "k10_ui.c"
         "fonts/k10_font_24.c" "fonts/k10_font_16.c"
    INCLUDE_DIRS "."
    EMBED_FILES "test-zh.pcm" "reference-answer.pcm"
    PRIV_REQUIRES lingasr lingtts lvgl esp_driver_i2s esp_driver_i2c esp_driver_spi esp_driver_gpio esp_driver_usb_serial_jtag esp_timer heap)
if(TEST_FFT_RAM)
 target_compile_definitions(${COMPONENT_LIB} PRIVATE TEST_FFT_RAM=1)
endif()
target_link_libraries(${COMPONENT_LIB} PRIVATE m)
