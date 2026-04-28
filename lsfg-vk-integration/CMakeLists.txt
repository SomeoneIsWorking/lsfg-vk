set(INTEGRATION_SOURCES
    "src/presenter.cpp")

add_library(lsfg-vk-integration STATIC ${INTEGRATION_SOURCES})

target_link_libraries(lsfg-vk-integration
    PUBLIC lsfg-vk-backend)

target_include_directories(lsfg-vk-integration
    PUBLIC include)

if(LSFGVK_INSTALL_DEVELOP)
    install(TARGETS lsfg-vk-integration
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
    install(DIRECTORY "include/lsfg-vk-integration/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/lsfg-vk-integration"
        FILES_MATCHING PATTERN "*.hpp")
endif()
