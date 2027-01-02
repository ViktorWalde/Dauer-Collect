# Packaging and installation for DauerCollect (CMake install + CPack).
#
# Generates `cmake --install` rules and CPack configuration to produce reproducible release
# artifacts (.deb and .tar.gz) from the Release binary. Only included when DauerCollect is
# the top-level project and the executable is enabled.

include(GNUInstallDirs)

set(
  DAUERCOLLECT_PACKAGE_VERSION
  "${PROJECT_VERSION}"
  CACHE STRING
  "Version used in packaging artifacts (e.g. 1.0.0)"
)
string(REGEX REPLACE "^v" "" DAUERCOLLECT_PACKAGE_VERSION_CLEAN "${DAUERCOLLECT_PACKAGE_VERSION}")

# Adapt the binary path in the systemd unit to the install prefix:
# - /usr/local (manual install or .tar.gz) -> /usr/local/bin/dauercollect_app
# - /usr (.deb package)                    -> /usr/bin/dauercollect_app
file(READ "${PROJECT_SOURCE_DIR}/packaging/dauercollect.service" _dauercollect_service_content)
string(
  REPLACE
    "/usr/local/bin/dauercollect_app"
    "${CMAKE_INSTALL_FULL_BINDIR}/dauercollect_app"
    _dauercollect_service_content
    "${_dauercollect_service_content}"
)
set(_dauercollect_generated_service "${CMAKE_CURRENT_BINARY_DIR}/packaging/dauercollect.service")
file(WRITE "${_dauercollect_generated_service}" "${_dauercollect_service_content}")

install(
  TARGETS dauercollect_app
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

install(
  FILES "${_dauercollect_generated_service}"
  DESTINATION "lib/systemd/system"
)

install(
  PROGRAMS
    "${PROJECT_SOURCE_DIR}/packaging/install.sh"
    "${PROJECT_SOURCE_DIR}/packaging/uninstall.sh"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/dauercollect"
)

install(
  FILES
    "${PROJECT_SOURCE_DIR}/README.md"
    "${PROJECT_SOURCE_DIR}/docs/ARCHITECTURE.md"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/dauercollect"
)

set(CPACK_PACKAGE_NAME "dauercollect")
set(CPACK_PACKAGE_VENDOR "DauerCollect")
set(CPACK_PACKAGE_VERSION "${DAUERCOLLECT_PACKAGE_VERSION_CLEAN}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(
  CPACK_PACKAGE_DESCRIPTION
  "CAN/J1939 telemetry collector for agricultural machinery on Linux, with durable disk queuing and MQTT 3.1.1 QoS 1 publishing."
)
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/ViktorWalde/Dauer-Collect")
set(CPACK_PACKAGE_CONTACT "DauerCollect <noreply@users.noreply.github.com>")
set(CPACK_STRIP_FILES ON)
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")

set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_FILE_NAME "DEB-DEFAULT")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)
set(
  CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
  "${PROJECT_SOURCE_DIR}/packaging/debian/postinst;${PROJECT_SOURCE_DIR}/packaging/debian/prerm"
)

find_program(DAUERCOLLECT_DPKG_SHLIBDEPS dpkg-shlibdeps)
if(DAUERCOLLECT_DPKG_SHLIBDEPS)
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
else()
  # Minimal image without dpkg-dev: declare basic glibc and libstdc++ dependencies.
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6, libstdc++6")
endif()

include(CPack)
