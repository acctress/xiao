include(FetchContent)

FetchContent_Declare(catch2
    URL      https://github.com/catchorg/Catch2/archive/refs/tags/v3.7.1.tar.gz
    URL_HASH SHA256=c991b247a1a0d7bb9c39aa35faf0fe9e19764213f28ffba3109388e62ee0269c
)
FetchContent_MakeAvailable(catch2)

add_executable(xiao_bench bench_opt.cpp bench_suite.cpp samples_reporter.cpp)
target_include_directories(xiao_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests")
target_link_libraries(xiao_bench PRIVATE xiao::xiao Catch2::Catch2WithMain)
