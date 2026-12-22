# A personal version is picked at build time:  idf.py ... -D PERSON=sam build
# It's the file personal/<name>.c at the top of the repo (that folder is never committed).
set(srcs "main.c" "theme_default.c")
set(defs "")
if(PERSON)
    set(person_src "${CMAKE_CURRENT_LIST_DIR}/../../personal/${PERSON}.c")
    if(NOT EXISTS "${person_src}")
        message(FATAL_ERROR "No personal version at ${person_src}")
    endif()
    list(APPEND srcs "${person_src}")
    set(defs "LIGHT_PERSON")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
    REQUIRES esp_lcd esp_driver_gpio esp_driver_spi esp_driver_usb_serial_jtag esp_timer nvs_flash
)
if(BENCH)   # -D BENCH=1: a test build that reports its frame rate. Never for a real light.
    list(APPEND defs "LIGHT_BENCH")
endif()
if(USBTEST)   # -D USBTEST=1: a test build that fakes a USB hiccup. Never for a real light.
    list(APPEND defs "LIGHT_USBTEST")
endif()
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)   # drawing is the slow part
if(defs)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ${defs})
endif()
