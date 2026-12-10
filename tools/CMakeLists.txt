find_package(ZLIB REQUIRED)

add_executable(itch_replay itch_replay.cpp)
target_link_libraries(itch_replay PRIVATE me ZLIB::ZLIB)

add_executable(itch_slice itch_slice.cpp)
target_link_libraries(itch_slice PRIVATE me ZLIB::ZLIB)
