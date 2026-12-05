# Debian package, built with `cpack` in a release build directory:
#
#   cmake --preset release && cmake --build --preset release
#   cd build/release && cpack
#
# The package installs to /usr. Its library dependencies are worked out from
# the binary by dpkg-shlibdeps; the Qt plugins it loads at run time are added
# by hand, since no binary links them.
#
# Distributions name the same Qt libraries differently (libqt6gui6 on Debian
# 13, libqt6gui6t64 on Ubuntu 24.04), so a package is built on, and for, each
# one. The revision names it: inkwell_0.5.0-1~debian13_amd64.deb.

set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME inkwell)
set(CPACK_PACKAGE_CONTACT "Shamir <64509621+Shezitt@users.noreply.github.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "fast, native notes app that never loses what you wrote")
set(CPACK_PACKAGE_DESCRIPTION
    "Inkwell keeps notes in pages inside nested folders, opens them in tabs and\n\
formats their Markdown as you type. Every change is saved on its own and\n\
survives a crash or a power cut.")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_STRIP_FILES ON)

set(INKWELL_DEB_DISTRIBUTION
    ""
    CACHE STRING "Distribution the package is for, such as debian13 (default: this system)")
if(NOT INKWELL_DEB_DISTRIBUTION AND EXISTS /etc/os-release)
  file(STRINGS /etc/os-release _os_id REGEX "^ID=")
  file(STRINGS /etc/os-release _os_version REGEX "^VERSION_ID=")
  string(REGEX REPLACE "^ID=\"?([^\"]*)\"?$" "\\1" _os_id "${_os_id}")
  string(REGEX REPLACE "^VERSION_ID=\"?([^\"]*)\"?$" "\\1" _os_version "${_os_version}")
  set(INKWELL_DEB_DISTRIBUTION "${_os_id}${_os_version}")
endif()
set(CPACK_DEBIAN_PACKAGE_RELEASE "1")
if(INKWELL_DEB_DISTRIBUTION)
  string(APPEND CPACK_DEBIAN_PACKAGE_RELEASE "~${INKWELL_DEB_DISTRIBUTION}")
endif()
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT) # inkwell_<version>-<release>_<arch>.deb
set(CPACK_DEBIAN_PACKAGE_SECTION editors)
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "${PROJECT_HOMEPAGE_URL}")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
# The SQLite driver, and the platform plugins that put a window on screen.
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6sql6-sqlite, qt6-qpa-plugins")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "qt6-wayland")

include(CPack)
