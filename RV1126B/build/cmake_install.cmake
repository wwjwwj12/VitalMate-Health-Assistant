# Install script for directory: /home/wwj/linux/rv1126b/app/yolov8_test

# Set the install prefix
if(NOT DEFINED CMAKE_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "/usr/local")
endif()
string(REGEX REPLACE "/$" "" CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")

# Set the install configuration name.
if(NOT DEFINED CMAKE_INSTALL_CONFIG_NAME)
  if(BUILD_TYPE)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" ""
           CMAKE_INSTALL_CONFIG_NAME "${BUILD_TYPE}")
  else()
    set(CMAKE_INSTALL_CONFIG_NAME "Release")
  endif()
  message(STATUS "Install configuration: \"${CMAKE_INSTALL_CONFIG_NAME}\"")
endif()

# Set the component getting installed.
if(NOT CMAKE_INSTALL_COMPONENT)
  if(COMPONENT)
    message(STATUS "Install component: \"${COMPONENT}\"")
    set(CMAKE_INSTALL_COMPONENT "${COMPONENT}")
  else()
    set(CMAKE_INSTALL_COMPONENT)
  endif()
endif()

# Install shared libraries without execute permission?
if(NOT DEFINED CMAKE_INSTALL_SO_NO_EXE)
  set(CMAKE_INSTALL_SO_NO_EXE "1")
endif()

# Is this installation the result of a crosscompile?
if(NOT DEFINED CMAKE_CROSSCOMPILING)
  set(CMAKE_CROSSCOMPILING "TRUE")
endif()

# Set default install directory permissions.
if(NOT DEFINED CMAKE_OBJDUMP)
  set(CMAKE_OBJDUMP "/home/wwj/linux/rv1126b/work/ELF-RV1126B-linux-source/prebuilts/gcc/linux-x86/aarch64/gcc-arm-10.3-2021.07-x86_64-aarch64-none-linux-gnu/bin/aarch64-none-linux-gnu-objdump")
endif()

if("x${CMAKE_INSTALL_COMPONENT}x" STREQUAL "xUnspecifiedx" OR NOT CMAKE_INSTALL_COMPONENT)
  if(EXISTS "$ENV{DESTDIR}/home/wwj/linux/rv1126b/app/yolov8_test/install/test1" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}/home/wwj/linux/rv1126b/app/yolov8_test/install/test1")
    file(RPATH_CHECK
         FILE "$ENV{DESTDIR}/home/wwj/linux/rv1126b/app/yolov8_test/install/test1"
         RPATH "")
  endif()
  list(APPEND CMAKE_ABSOLUTE_DESTINATION_FILES
   "/home/wwj/linux/rv1126b/app/yolov8_test/install/test1")
  if(CMAKE_WARN_ON_ABSOLUTE_INSTALL_DESTINATION)
    message(WARNING "ABSOLUTE path INSTALL DESTINATION : ${CMAKE_ABSOLUTE_DESTINATION_FILES}")
  endif()
  if(CMAKE_ERROR_ON_ABSOLUTE_INSTALL_DESTINATION)
    message(FATAL_ERROR "ABSOLUTE path INSTALL DESTINATION forbidden (by caller): ${CMAKE_ABSOLUTE_DESTINATION_FILES}")
  endif()
  file(INSTALL DESTINATION "/home/wwj/linux/rv1126b/app/yolov8_test/install" TYPE EXECUTABLE FILES "/home/wwj/linux/rv1126b/app/yolov8_test/build/test1")
  if(EXISTS "$ENV{DESTDIR}/home/wwj/linux/rv1126b/app/yolov8_test/install/test1" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}/home/wwj/linux/rv1126b/app/yolov8_test/install/test1")
    file(RPATH_CHANGE
         FILE "$ENV{DESTDIR}/home/wwj/linux/rv1126b/app/yolov8_test/install/test1"
         OLD_RPATH "/usr/lib/aarch64-linux-gnu:/usr/lib/lapack:/usr/lib/blas:/home/wwj/linux/rv1126b/app/yolov8_test/3rdparty/librga/lib:/home/wwj/linux/rv1126b/app/yolov8_test/3rdparty/rknpu2/lib:"
         NEW_RPATH "")
    if(CMAKE_INSTALL_DO_STRIP)
      execute_process(COMMAND "/home/wwj/linux/rv1126b/work/ELF-RV1126B-linux-source/prebuilts/gcc/linux-x86/aarch64/gcc-arm-10.3-2021.07-x86_64-aarch64-none-linux-gnu/bin/aarch64-none-linux-gnu-strip" "$ENV{DESTDIR}/home/wwj/linux/rv1126b/app/yolov8_test/install/test1")
    endif()
  endif()
endif()

if(NOT CMAKE_INSTALL_LOCAL_ONLY)
  # Include the install script for each subdirectory.
  include("/home/wwj/linux/rv1126b/app/yolov8_test/build/3rdparty.out/cmake_install.cmake")
  include("/home/wwj/linux/rv1126b/app/yolov8_test/build/utils.out/cmake_install.cmake")
  include("/home/wwj/linux/rv1126b/app/yolov8_test/build/ai.out/cmake_install.cmake")
  include("/home/wwj/linux/rv1126b/app/yolov8_test/build/lvgl.out/cmake_install.cmake")

endif()

if(CMAKE_INSTALL_COMPONENT)
  set(CMAKE_INSTALL_MANIFEST "install_manifest_${CMAKE_INSTALL_COMPONENT}.txt")
else()
  set(CMAKE_INSTALL_MANIFEST "install_manifest.txt")
endif()

string(REPLACE ";" "\n" CMAKE_INSTALL_MANIFEST_CONTENT
       "${CMAKE_INSTALL_MANIFEST_FILES}")
file(WRITE "/home/wwj/linux/rv1126b/app/yolov8_test/build/${CMAKE_INSTALL_MANIFEST}"
     "${CMAKE_INSTALL_MANIFEST_CONTENT}")
