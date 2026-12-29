# vcpkg's own arm64-osx, and in addition the oldest system that the libraries run on. The number is
# the one in CMakeLists.txt; without it they are made for the system that builds them.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

set(VCPKG_CMAKE_SYSTEM_NAME Darwin)
set(VCPKG_OSX_ARCHITECTURES arm64)
set(VCPKG_OSX_DEPLOYMENT_TARGET 26.0)

# The Vulkan loader looks for drivers in the folder of settings of its installation. That is
# vcpkg's on the computer that builds it, and on every other computer one that anybody could make.
if(PORT STREQUAL "vulkan-loader")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DCMAKE_INSTALL_SYSCONFDIR=/etc)
endif()
