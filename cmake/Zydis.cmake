include(FetchContent)

FetchContent_Declare(zydis
        URL https://github.com/zyantific/zydis/releases/download/v4.1.0/zydis-amalgamated.tar.gz
        URL_HASH SHA256=aa9b82be3a37a2998bd8e16cf583bbf2b6c3d80e97dc20504169dc32ca1ced59
)
FetchContent_MakeAvailable(zydis)

add_library(zydis STATIC "${zydis_SOURCE_DIR}/Zydis.c")
target_include_directories(zydis PUBLIC "${zydis_SOURCE_DIR}")
target_compile_definitions(zydis PUBLIC ZYDIS_STATIC_BUILD ZYCORE_STATIC_BUILD)
set_target_properties(zydis PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON FOLDER deps)
