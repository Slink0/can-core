cmake_minimum_required(VERSION 3.16)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)

project(raspi_can_core_pkg)

find_package(ament_cmake REQUIRED)
find_package(Threads REQUIRED)

# Shared so that every plugin in the process shares one CanBusRegistry
add_library(${PROJECT_NAME} SHARED
    src/version.cpp
    src/socketcan_port.cpp
    src/can_bus.cpp
    src/can_bus_registry.cpp
    src/rt_utils.cpp
)

target_include_directories(${PROJECT_NAME} PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include/${PROJECT_NAME}>
)

target_link_libraries(${PROJECT_NAME} PUBLIC Threads::Threads)

install (TARGETS ${PROJECT_NAME}
    EXPORT export_${PROJECT_NAME}
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
    RUNTIME DESTINATION bin
)

install(DIRECTORY include/ DESTINATION include/${PROJECT_NAME})
ament_export_targets(export_${PROJECT_NAME} HAS_LIBRARY_TARGET)
ament_export_dependencies(Threads)

if(BUILD_TESTING)
  find_package(ament_cmake_gtest REQUIRED)
  ament_add_gtest(test_smoke test/test_smoke.cpp)
  ament_add_gtest(test_latest_value test/test_latest_values.cpp)
  ament_add_gtest(test_can_bus test/test_can_bus.cpp)
  ament_add_gtest(test_registry test/test_registry.cpp)
  ament_add_gtest(test_rt_utils test/test_rt_utils.cpp)
  target_link_libraries(test_smoke ${PROJECT_NAME})
  target_link_libraries(test_latest_value ${PROJECT_NAME})
  target_link_libraries(test_can_bus ${PROJECT_NAME})
  target_link_libraries(test_registry ${PROJECT_NAME})
  target_link_libraries(test_rt_utils ${PROJECT_NAME})
endif()

ament_package()
