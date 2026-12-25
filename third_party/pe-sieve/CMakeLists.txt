# Neshter'in derleme tanimi: kaynaklar degistirilmedi. Windows'a yaptiklari cagrilar suzgec/uyarla.h uzerinden gecer
file(GLOB PSS scanners/*.cpp postprocessors/*.cpp postprocessors/imp_rec/*.cpp utils/*.cpp stats/*.cpp
  libpeconv/libpeconv/src/*.cpp sig_finder/sig_finder/*.cpp)
add_library(x_pesieve STATIC ${PSS})
target_include_directories(x_pesieve SYSTEM PUBLIC . include libpeconv/libpeconv/include sig_finder/sig_finder/include)
target_compile_options(x_pesieve PRIVATE /utf-8 /EHsc /w /FI${CMAKE_SOURCE_DIR}/../suzgec/uyarla.h)
target_compile_definitions(x_pesieve PRIVATE _CRT_SECURE_NO_WARNINGS)
set_target_properties(x_pesieve PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded)
