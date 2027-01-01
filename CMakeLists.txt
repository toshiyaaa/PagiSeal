cmake_minimum_required(VERSION 3.24)
project(PagiSeal VERSION 0.0.6 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# MuPDF はソースから作ったものを使う（版と SHA-256 は scripts/fetch_mupdf.sh）
set(MUPDF_ROOT "" CACHE PATH "ビルド済みの MuPDF のソースフォルダ")
if(NOT EXISTS "${MUPDF_ROOT}/include/mupdf/fitz.h")
  message(FATAL_ERROR "MUPDF_ROOT に MuPDF のフォルダを指定してください（scripts/fetch_mupdf.sh）")
endif()

add_library(mupdf_deps INTERFACE)
target_include_directories(mupdf_deps SYSTEM INTERFACE "${MUPDF_ROOT}/include")
if(MSVC)
  # scripts/windows/build.ps1 が platform/win32/mupdf.sln から作る（x64 か ARM64・Release・/MD）。
  # そのため、アプリも Release か RelWithDebInfo で作る（Debug は実行時ライブラリが違い、リンクできない）
  set(MUPDF_LIBDIR "${MUPDF_ROOT}/platform/win32/x64/Release" CACHE PATH "")
  file(GLOB MUPDF_LIBS "${MUPDF_LIBDIR}/lib*.lib")
  list(FILTER MUPDF_LIBS EXCLUDE REGEX "libmutool|libfreeglut|libcurl")
  if(NOT MUPDF_LIBS)
    message(FATAL_ERROR "MuPDF のライブラリがありません: ${MUPDF_LIBDIR}（scripts/windows/build.ps1）")
  endif()
  target_link_libraries(mupdf_deps INTERFACE ${MUPDF_LIBS})
else()
  set(MUPDF_LIBDIR "${MUPDF_ROOT}/build/release-tesseract")
  target_link_libraries(mupdf_deps INTERFACE
    "${MUPDF_LIBDIR}/libmupdf.a" "${MUPDF_LIBDIR}/libmupdf-third.a" m pthread)
endif()

# フォントから使う文字だけを取り出す部品。MuPDF に入っている HarfBuzz のソースを、別の DLL として作る（src/fontkit/FontKit.h）
add_library(pagiseal_fontkit SHARED src/fontkit/FontKit.cpp "${MUPDF_ROOT}/thirdparty/harfbuzz/src/harfbuzz-subset.cc")
target_compile_definitions(pagiseal_fontkit PRIVATE PAGISEAL_FONTKIT_BUILD)
target_include_directories(pagiseal_fontkit PUBLIC src SYSTEM PRIVATE "${MUPDF_ROOT}/thirdparty/harfbuzz/src")
if(MSVC)
  target_compile_options(pagiseal_fontkit PRIVATE /utf-8 /bigobj /EHsc)
  set_source_files_properties("${MUPDF_ROOT}/thirdparty/harfbuzz/src/harfbuzz-subset.cc" PROPERTIES COMPILE_OPTIONS "/w")
else()
  set_target_properties(pagiseal_fontkit PROPERTIES CXX_VISIBILITY_PRESET hidden)
endif()

add_library(pagiseal_core STATIC
  src/core/pdf/Context.cpp
  src/core/pdf/Document.cpp
  src/core/pdf/Attachments.cpp
  src/core/pdf/BoxFinder.cpp
  src/core/pdf/Compare.cpp
  src/core/pdf/Convert.cpp
  src/core/pdf/FontEmbed.cpp
  src/core/pdf/Form.cpp
  src/core/pdf/HandReader.cpp
  src/core/pdf/Images.cpp
  src/core/pdf/Linearize.cpp
  src/core/pdf/Links.cpp
  src/core/pdf/Marks.cpp
  src/core/pdf/Ocr.cpp
  src/core/pdf/PageContent.cpp
  src/core/pdf/Pages.cpp
  src/core/pdf/Redact.cpp
  src/core/pdf/Signature.cpp
  src/core/pdf/TextEditor.cpp
  src/core/pdf/TextSearch.cpp
  src/core/pdf/TextTidy.cpp)
target_include_directories(pagiseal_core PUBLIC src)
target_link_libraries(pagiseal_core PUBLIC mupdf_deps pagiseal_fontkit)
# 電子署名（Apache License 2.0）
find_package(OpenSSL 3.2 REQUIRED COMPONENTS Crypto)
target_link_libraries(pagiseal_core PRIVATE OpenSSL::Crypto)
# 文字認識。MuPDF に入っている Tesseract をそのまま使う
target_include_directories(pagiseal_core SYSTEM PRIVATE
  "${MUPDF_ROOT}/thirdparty/tesseract/include" "${MUPDF_ROOT}/scripts/tesseract")
# 手書きの文字認識。動かす部品（ONNX Runtime）は、使うときに読み込むので、ここではヘッダーだけを使う
set(ONNXRUNTIME_ROOT "" CACHE PATH "ONNX Runtime の配布物を広げたフォルダ（include と lib がある）")
if(NOT EXISTS "${ONNXRUNTIME_ROOT}/include/onnxruntime_cxx_api.h")
  message(FATAL_ERROR "ONNX Runtime がありません: ${ONNXRUNTIME_ROOT}（scripts/windows/build.ps1 か scripts/fetch_onnxruntime.sh）")
endif()
if(WIN32)
  set(ONNXRUNTIME_LIBRARY "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll")
else()
  set(ONNXRUNTIME_LIBRARY "${ONNXRUNTIME_ROOT}/lib/libonnxruntime.so.1")
  target_link_libraries(pagiseal_core PRIVATE ${CMAKE_DL_LIBS})
endif()
target_include_directories(pagiseal_core SYSTEM PRIVATE "${ONNXRUNTIME_ROOT}/include")
if(MSVC)
  target_compile_options(pagiseal_core PUBLIC /utf-8 /W4 /permissive- /wd4611) # 4611: setjmp（Guard.h の決まりで安全にしている）
  target_compile_definitions(pagiseal_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(pagiseal_core PRIVATE -Wall -Wextra)
endif()

add_executable(pagiseal-cli src/cli/main.cpp)
target_link_libraries(pagiseal-cli PRIVATE pagiseal_core)

# ---- 画面
set(PAGISEAL_APP_ID "io.github.toshiyaaa.PagiSeal" CACHE STRING "デスクトップ環境で使うアプリの ID")
set(PAGISEAL_HOMEPAGE "https://apps.fhs.co.jp/pagiseal/" CACHE STRING "配布ページの URL。空なら［PagiSeal について］に［Web サイト］を出さない")
set(PAGISEAL_EXTRA_FONTS "" CACHE PATH "Linux 版に追加で入れる書体のフォルダ（scripts/fetch_fonts.sh）")
option(PAGISEAL_BUILD_APP "画面のあるアプリを作る（Qt 6.8 以上が必要）" ON)
option(PAGISEAL_BUILD_TESTS "テストを作る" ON)
if(PAGISEAL_BUILD_APP)
  find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Svg PrintSupport Network TextToSpeech)
  qt_standard_project_setup()

  # 印鑑と注釈の図形（画面の部品は使わない）
  qt_add_library(pagiseal_stamp STATIC
    src/core/stamp/DateText.cpp src/core/stamp/DateText.h
    src/core/stamp/Drawing.cpp src/core/stamp/Drawing.h
    src/core/stamp/FieldLook.cpp src/core/stamp/FieldLook.h
    src/core/stamp/GlyphPath.cpp src/core/stamp/GlyphPath.h
    src/core/stamp/MarkSpec.cpp src/core/stamp/MarkSpec.h
    src/core/stamp/StampTemplate.cpp src/core/stamp/StampTemplate.h)
  target_link_libraries(pagiseal_stamp PUBLIC pagiseal_core Qt6::Gui)

  qt_add_library(pagiseal_app STATIC
    src/app/AboutDialog.cpp src/app/AboutDialog.h
    src/app/BatchTools.cpp src/app/BatchTools.h
    src/app/BackgroundTask.cpp src/app/BackgroundTask.h
    src/app/ColorButton.cpp src/app/ColorButton.h
    src/app/CombineDialog.cpp src/app/CombineDialog.h
    src/app/CompareTools.cpp src/app/CompareTools.h
    src/app/ConvertTools.cpp src/app/ConvertTools.h
    src/platform/OfficeConverter.cpp src/platform/OfficeConverter.h
    src/app/DocumentTools.cpp src/app/DocumentTools.h
    src/app/DocumentTab.cpp src/app/DocumentTab.h
    src/app/DocumentTabs.cpp src/app/DocumentTabs.h
    src/app/DocumentWorker.cpp src/app/DocumentWorker.h
    src/app/EditBar.cpp src/app/EditBar.h
    src/app/FontCatalog.cpp src/app/FontCatalog.h
    src/app/FormTools.cpp src/app/FormTools.h
    src/app/ImageFile.cpp src/app/ImageFile.h
    src/app/InputEdit.cpp src/app/InputEdit.h
    src/app/TextFormatBar.cpp src/app/TextFormatBar.h
    src/app/EditLayer.cpp src/app/EditLayer.h
    src/app/MainWindow.cpp src/app/MainWindow.h
    src/app/MarkBar.cpp src/app/MarkBar.h
    src/app/MarkLayer.cpp src/app/MarkLayer.h
    src/app/MarkPanel.cpp src/app/MarkPanel.h
    src/app/OcrTools.cpp src/app/OcrTools.h
    src/app/OutlinePanel.cpp src/app/OutlinePanel.h
    src/app/PageActions.cpp src/app/PageActions.h
    src/app/PageDialogs.cpp src/app/PageDialogs.h
    src/app/PageLayout.cpp src/app/PageLayout.h
    src/app/PageRange.cpp src/app/PageRange.h
    src/app/PageView.cpp src/app/PageView.h
    src/app/Printing.cpp src/app/Printing.h
    src/app/Reader.cpp src/app/Reader.h
    src/app/RecentList.cpp src/app/RecentList.h
    src/app/RedactTools.cpp src/app/RedactTools.h
    src/app/Recovery.cpp src/app/Recovery.h
    src/app/SearchPanel.cpp src/app/SearchPanel.h
    src/app/Setup.cpp src/app/Setup.h
    src/app/SignTools.cpp src/app/SignTools.h
    src/app/SlideShow.cpp src/app/SlideShow.h
    src/platform/KeepAwake.cpp src/platform/KeepAwake.h
    src/platform/SingleInstance.cpp src/platform/SingleInstance.h
    src/app/StampEditor.cpp src/app/StampEditor.h
    src/app/StampLibrary.cpp src/app/StampLibrary.h
    src/app/StampPanel.cpp src/app/StampPanel.h
    src/app/Theme.cpp src/app/Theme.h
    src/app/TextPicker.cpp src/app/TextPicker.h
    src/app/ToolDialog.cpp src/app/ToolDialog.h
    src/app/ToolStrip.cpp src/app/ToolStrip.h
    src/app/ToolbarDialog.cpp src/app/ToolbarDialog.h
    src/app/ThumbnailPanel.cpp src/app/ThumbnailPanel.h)
  target_link_libraries(pagiseal_app PUBLIC pagiseal_stamp Qt6::Widgets Qt6::Svg Qt6::PrintSupport Qt6::Network Qt6::TextToSpeech)
  target_compile_definitions(pagiseal_app PRIVATE
    PAGISEAL_VERSION="${PROJECT_VERSION}" PAGISEAL_APP_ID="${PAGISEAL_APP_ID}" PAGISEAL_HOMEPAGE="${PAGISEAL_HOMEPAGE}"
    PAGISEAL_TESSDATA_SOURCE="$<$<NOT:$<CONFIG:Release>>:${CMAKE_SOURCE_DIR}/resources/tessdata>"
    PAGISEAL_HANDWRITING_SOURCE="$<$<NOT:$<CONFIG:Release>>:${CMAKE_SOURCE_DIR}/resources/handwriting>"
    PAGISEAL_ONNXRUNTIME_SOURCE="$<$<NOT:$<CONFIG:Release>>:${ONNXRUNTIME_LIBRARY}>"
    PAGISEAL_FONT_SOURCE="$<$<NOT:$<CONFIG:Release>>:${CMAKE_SOURCE_DIR}/resources/fonts>"
    PAGISEAL_GUIDE_SOURCE="$<$<NOT:$<CONFIG:Release>>:${CMAKE_SOURCE_DIR}/docs/manual/PagiSeal-Guide.pdf>")
  if(NOT MSVC)
    target_compile_options(pagiseal_app PRIVATE -Wall -Wextra)
  endif()

  qt_add_executable(pagiseal WIN32 src/app/main.cpp)
  if(WIN32)
    string(REPLACE "." "," PAGISEAL_VERSION_COMMAS "${PROJECT_VERSION}.0")
    configure_file(resources/windows/pagiseal.rc.in "${CMAKE_BINARY_DIR}/pagiseal.rc" @ONLY)
    target_sources(pagiseal PRIVATE "${CMAKE_BINARY_DIR}/pagiseal.rc")
    # アイコンだけを変えたときも、exe に入れ直す
    set_source_files_properties("${CMAKE_BINARY_DIR}/pagiseal.rc" PROPERTIES OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/assets/icon/pagiseal.ico")
  endif()
  target_link_libraries(pagiseal PRIVATE pagiseal_app)

  # 静的ライブラリに入れた資源は取り込まれないことがあるため、実行ファイルごとに入れる
  file(GLOB ICON_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/resources/icons/*.svg")
  file(GLOB APP_ICON_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/assets/icon/pagiseal_*.png")
  function(pagiseal_resources target)
    qt_add_resources(${target} "${target}_icons" PREFIX "/icons" BASE "${CMAKE_SOURCE_DIR}/resources/icons" FILES ${ICON_FILES})
    qt_add_resources(${target} "${target}_app" PREFIX "/app" BASE "${CMAKE_SOURCE_DIR}/assets/icon"
      FILES "${CMAKE_SOURCE_DIR}/assets/icon/pagiseal.svg" ${APP_ICON_FILES})
    qt_add_resources(${target} "${target}_licenses" PREFIX "/licenses" BASE "${CMAKE_SOURCE_DIR}"
      FILES "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/THIRD_PARTY.md")
  endfunction()
  pagiseal_resources(pagiseal)

  if(WIN32)
    # 1 つのフォルダに、exe・Qt の DLL・フォントをまとめる（インストーラーの元にする）
    # この 2 つは、install のときに読まれる
    install(CODE "set(QT_DEPLOY_BIN_DIR \".\")\nset(QT_DEPLOY_PLUGINS_DIR \"plugins\")")
    # Visual C++ の実行時の DLL も一緒に入れ、別に入れなくても動くようにする
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
    include(InstallRequiredSystemLibraries)
    install(TARGETS pagiseal pagiseal_fontkit RUNTIME DESTINATION .)
    file(GLOB FONT_FILES "${CMAKE_SOURCE_DIR}/resources/fonts/*")
    install(FILES ${FONT_FILES} DESTINATION fonts)
    file(GLOB TESSDATA_FILES "${CMAKE_SOURCE_DIR}/resources/tessdata/*")
    install(FILES ${TESSDATA_FILES} DESTINATION tessdata)
    install(DIRECTORY resources/handwriting DESTINATION .)
    install(FILES "${ONNXRUNTIME_LIBRARY}" DESTINATION .)
    install(DIRECTORY resources/licenses/onnxruntime DESTINATION licenses)
    install(FILES docs/manual/PagiSeal-Guide.pdf DESTINATION manual RENAME "使い方ガイド.pdf")
    # Windows でそのまま開けるように、拡張子を .txt にする
    install(FILES LICENSE DESTINATION licenses RENAME LICENSE.txt)
    install(FILES THIRD_PARTY.md DESTINATION licenses RENAME THIRD-PARTY-NOTICES.txt)
    install(FILES resources/licenses/mupdf-third-party.txt resources/licenses/openssl.txt DESTINATION licenses)
    install(DIRECTORY resources/licenses/qt DESTINATION licenses)
    # 電子署名に使う OpenSSL の DLL
    if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
      set(OPENSSL_DLL_ARCH arm64)
    else()
      set(OPENSSL_DLL_ARCH x64)
    endif()
    file(GLOB OPENSSL_DLLS "${OPENSSL_INCLUDE_DIR}/../bin/libcrypto-*-${OPENSSL_DLL_ARCH}.dll")
    if(NOT OPENSSL_DLLS)
      file(GLOB OPENSSL_DLLS "${OPENSSL_INCLUDE_DIR}/../libcrypto-*-${OPENSSL_DLL_ARCH}.dll")
    endif()
    if(NOT OPENSSL_DLLS)
      message(WARNING "libcrypto の DLL が見つかりません。配布用のフォルダに手で入れてください")
    endif()
    install(FILES ${OPENSSL_DLLS} DESTINATION .)
    qt_generate_deploy_app_script(TARGET pagiseal OUTPUT_SCRIPT DEPLOY_SCRIPT NO_UNSUPPORTED_PLATFORM_ERROR
      # 使わない部品（動画、PDF の画像としての読み込み、画面描画の予備）は入れない
      DEPLOY_TOOL_OPTIONS --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler
        --exclude-plugins ffmpegmediaplugin,qpdf --translations ja)
    install(SCRIPT ${DEPLOY_SCRIPT})
  elseif(UNIX)
    include(GNUInstallDirs)
    install(TARGETS pagiseal RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(TARGETS pagiseal_fontkit LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    file(GLOB FONT_FILES "${CMAKE_SOURCE_DIR}/resources/fonts/*")
    if(PAGISEAL_EXTRA_FONTS)
      file(GLOB EXTRA_FONT_FILES "${PAGISEAL_EXTRA_FONTS}/*.ttf" "${PAGISEAL_EXTRA_FONTS}/*.txt")
      if(NOT EXTRA_FONT_FILES)
        message(FATAL_ERROR "追加の書体がありません: ${PAGISEAL_EXTRA_FONTS}（scripts/fetch_fonts.sh）")
      endif()
    endif()
    install(FILES ${FONT_FILES} ${EXTRA_FONT_FILES} DESTINATION ${CMAKE_INSTALL_DATADIR}/pagiseal/fonts)
    install(FILES docs/manual/PagiSeal-Guide.pdf DESTINATION ${CMAKE_INSTALL_DATADIR}/pagiseal/manual RENAME "使い方ガイド.pdf")
    file(GLOB TESSDATA_FILES "${CMAKE_SOURCE_DIR}/resources/tessdata/*")
    install(FILES ${TESSDATA_FILES} DESTINATION ${CMAKE_INSTALL_DATADIR}/pagiseal/tessdata)
    install(DIRECTORY resources/handwriting DESTINATION ${CMAKE_INSTALL_DATADIR}/pagiseal)
    file(REAL_PATH "${ONNXRUNTIME_LIBRARY}" ONNXRUNTIME_REAL)
    install(FILES "${ONNXRUNTIME_REAL}" DESTINATION ${CMAKE_INSTALL_LIBDIR} RENAME libonnxruntime.so.1)
    install(DIRECTORY resources/licenses/onnxruntime DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/pagiseal)
    install(FILES LICENSE THIRD_PARTY.md resources/licenses/mupdf-third-party.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/pagiseal)
    configure_file(flatpak/app.desktop.in "${CMAKE_BINARY_DIR}/${PAGISEAL_APP_ID}.desktop" @ONLY)
    configure_file(flatpak/app.metainfo.xml.in "${CMAKE_BINARY_DIR}/${PAGISEAL_APP_ID}.metainfo.xml" @ONLY)
    install(FILES "${CMAKE_BINARY_DIR}/${PAGISEAL_APP_ID}.desktop" DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES "${CMAKE_BINARY_DIR}/${PAGISEAL_APP_ID}.metainfo.xml" DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
    install(FILES assets/icon/pagiseal.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
      RENAME ${PAGISEAL_APP_ID}.svg)
  endif()
endif()

if(NOT PAGISEAL_BUILD_TESTS)
  return()
endif()
enable_testing()
add_executable(core_test tests/core_test.cpp)
target_link_libraries(core_test PRIVATE pagiseal_core OpenSSL::Crypto)
target_compile_definitions(core_test PRIVATE
  FONT_DIR="${CMAKE_SOURCE_DIR}/resources/fonts" TESSDATA_DIR="${CMAKE_SOURCE_DIR}/resources/tessdata"
  HANDWRITING_DIR="${CMAKE_SOURCE_DIR}/resources/handwriting" ONNXRUNTIME_LIBRARY="${ONNXRUNTIME_LIBRARY}" SAMPLE_DIR="${CMAKE_SOURCE_DIR}/tests/samples")
add_test(NAME core_test COMMAND core_test)

if(PAGISEAL_BUILD_APP)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  qt_add_executable(app_test tests/app_test.cpp)
  target_link_libraries(app_test PRIVATE pagiseal_app Qt6::Test)
  target_compile_definitions(app_test PRIVATE SAMPLE_DIR="${CMAKE_SOURCE_DIR}/tests/samples")
  pagiseal_resources(app_test)
  add_test(NAME app_test COMMAND app_test)
  # 拡大率 150% でも、紙面の位置と文字の選択がずれないこと
  add_test(NAME app_test_150 COMMAND app_test viewing selectAndCopy search modes)
  set_tests_properties(app_test_150 PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LC_ALL=ja_JP.UTF-8;QT_SCALE_FACTOR=1.5;PAGISEAL_SHOTS=")
  set_tests_properties(app_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LC_ALL=ja_JP.UTF-8")
endif()

if(WIN32)
  # テストのときだけ、OpenSSL と Qt の DLL がある場所を PATH に足す
  set_property(TEST core_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${OPENSSL_INCLUDE_DIR}/../bin")
  if(PAGISEAL_BUILD_APP)
    set_property(TEST app_test app_test_150 APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:${OPENSSL_INCLUDE_DIR}/../bin;PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
  endif()
endif()
