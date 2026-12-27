add_executable(xiao_example_jit_from_text jit-from-text/main.cpp)
target_link_libraries(xiao_example_jit_from_text PRIVATE xiao::xiao)
add_test(NAME example.jit-from-text COMMAND xiao_example_jit_from_text)

add_executable(xiao_example_optimise optimise/main.cpp)
target_link_libraries(xiao_example_optimise PRIVATE xiao::xiao)
add_test(NAME example.optimise COMMAND xiao_example_optimise)

if (WIN32)
    add_executable(xiao_example_exceptions exceptions/main.cpp)
    target_link_libraries(xiao_example_exceptions PRIVATE xiao::xiao)
    add_test(NAME example.exceptions COMMAND xiao_example_exceptions)
endif ()
