# `cpack` in the build folder makes a .deb with the application and the Qt it was built
# with. Everything lives in <prefix>/lib/compass-studio-v2.
set(HOME lib/compass-studio-v2)
set(DOCS share/doc/compass-studio-v2)

get_target_property(qt_core Qt6::Core LOCATION)
get_filename_component(qt_lib ${qt_core} DIRECTORY)

# The path to the Qt of this machine is there while its libraries are collected, so that
# those of the system are not taken; then it is removed.
set_target_properties(compass-studio-v2 PROPERTIES INSTALL_RPATH "$ORIGIN/../lib:${qt_lib}")
install(TARGETS compass-studio-v2 RUNTIME DESTINATION ${HOME}/bin)
qt_generate_deploy_script(TARGET compass-studio-v2 OUTPUT_SCRIPT deploy_script CONTENT "
set(QT_DEPLOY_BIN_DIR ${HOME}/bin)
set(QT_DEPLOY_LIB_DIR ${HOME}/lib)
set(QT_DEPLOY_LIBEXEC_DIR ${HOME}/libexec)
set(QT_DEPLOY_PLUGINS_DIR ${HOME}/plugins)
set(QT_DEPLOY_QML_DIR ${HOME}/qml)
set(QT_DEPLOY_TRANSLATIONS_DIR ${HOME}/translations)
qt_deploy_runtime_dependencies(EXECUTABLE ${HOME}/bin/$<TARGET_FILE_NAME:compass-studio-v2> GENERATE_QT_CONF NO_TRANSLATIONS)
file(RPATH_CHANGE FILE \"\\\${QT_DEPLOY_PREFIX}/${HOME}/bin/$<TARGET_FILE_NAME:compass-studio-v2>\"
  OLD_RPATH \"\\$ORIGIN/../lib:${qt_lib}\" NEW_RPATH \"\\$ORIGIN/../lib\")
")
install(SCRIPT ${deploy_script})
install(CODE "
file(MAKE_DIRECTORY \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin\")
file(CREATE_LINK ../${HOME}/bin/compass-studio-v2 \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/compass-studio-v2\" SYMBOLIC)
")
install(FILES compass-studio-v2.desktop DESTINATION share/applications)
install(FILES compass-studio-v2.png DESTINATION share/icons/hicolor/256x256/apps)
install(FILES ../LICENSE THIRD_PARTY.md DESTINATION ${DOCS})
install(FILES ../LICENSE DESTINATION ${DOCS} RENAME copyright)
install(FILES ${blosc_SOURCE_DIR}/LICENSE.txt DESTINATION ${DOCS}/licenses RENAME c-blosc.txt)
install(DIRECTORY ${blosc_SOURCE_DIR}/LICENSES/ DESTINATION ${DOCS}/licenses)
install(FILES ZSTD.txt DESTINATION ${DOCS}/licenses)  # c-blosc leaves it out
install(FILES ${earcut_SOURCE_DIR}/LICENSE DESTINATION ${DOCS}/licenses RENAME earcut.txt)
foreach(text LGPL-3 GPL-3)
  if(EXISTS /usr/share/common-licenses/${text})
    install(FILES /usr/share/common-licenses/${text} DESTINATION ${DOCS}/licenses RENAME ${text}.txt)
  endif()
endforeach()

set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME compass-studio-v2)
set(CPACK_PACKAGE_CONTACT "Vlad Popovici")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Viewer and annotation editor for COMPASS pathology slides")
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_STRIP_FILES ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION science)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS ${qt_lib})
include(CPack)
