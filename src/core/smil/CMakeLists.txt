find_package(LibXml2 REQUIRED)

add_library(garlic_core_smil STATIC
    engine.cpp
    expr.cpp
    parser.cpp
    wallclock.cpp
    wipe.cpp
)
add_library(garlic::core::smil ALIAS garlic_core_smil)
garlic_core_set_options(garlic_core_smil)

# Includes are written as "smil/parser.hpp"
target_include_directories(garlic_core_smil PUBLIC ${PROJECT_SOURCE_DIR})

# libxml2 only in the .cpp files, the headers are plain C++; the engine uses Clock and Logger
target_link_libraries(garlic_core_smil PUBLIC garlic::core::common garlic::core::logger PRIVATE LibXml2::LibXml2)
