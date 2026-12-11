find_package(Threads REQUIRED)

add_executable(me_bench me_bench.cpp)
target_link_libraries(me_bench PRIVATE me Threads::Threads)

add_executable(me_alloc_proof alloc_proof.cpp alloc_counter.cpp)
target_link_libraries(me_alloc_proof PRIVATE me)

add_executable(me_ring_bench ring_bench.cpp)
target_link_libraries(me_ring_bench PRIVATE me Threads::Threads)

add_executable(me_stream_stats stream_stats.cpp)
target_link_libraries(me_stream_stats PRIVATE me)
