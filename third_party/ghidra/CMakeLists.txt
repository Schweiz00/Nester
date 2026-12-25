# Ghidra'nin C++ cozucusu ve SLEIGH islemci motoru (Apache 2.0; bkz. LICENSE, NOTICE, ../KAYNAKLAR.txt).
# Ustteki tanimlar (UNICODE gibi) bu koda uygulanmasin diye ayri klasor.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "")
file(GLOB GHIDRA_SRC CONFIGURE_DEPENDS decompile/*.cc decompile/*.hh)
set(GHIDRA_Z zlib/adler32.c zlib/deflate.c zlib/inffast.c zlib/inflate.c zlib/inftrees.c zlib/trees.c zlib/zutil.c)
add_library(ghidra STATIC ${GHIDRA_SRC} ${GHIDRA_Z})
target_compile_definitions(ghidra PRIVATE NOMINMAX NO_GZIP _WINDOWS _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE PUBLIC LOCAL_ZLIB)
target_compile_options(ghidra PRIVATE /w /MP /bigobj $<$<COMPILE_LANGUAGE:CXX>:/permissive->)
target_include_directories(ghidra PUBLIC decompile)

# Islemci tanimlarini (.slaspec) derleyen arac; yalnizca tanimlar yenilenirken gerekir (tools/islemci_derle.py)
add_executable(sleighc EXCLUDE_FROM_ALL sleighc/slgh_compile.cc sleighc/slghparse.cc sleighc/slghscan.cc)
target_compile_definitions(sleighc PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
target_compile_options(sleighc PRIVATE /w /MP /bigobj)
target_include_directories(sleighc PRIVATE sleighc)
target_link_libraries(sleighc PRIVATE ghidra)
