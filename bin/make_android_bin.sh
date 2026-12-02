#!/bash/bin

NDK_BUILD_PATH="/prj/qct/corebsp_labdata_0002/flashval/arm_build_tools/android-ndk-r23b/ndk-build"

if [ -e $NDK_BUILD_PATH ]
then
    $NDK_BUILD_PATH NDK_APPLICATION_MK="Android_standalone.mk" APP_BUILD_SCRIPT="Android_standalone.mk" NDK_LIBS_OUT="./libs/LA" NDK_PROJECT_PATH="./" NDK_DEBUG=0
else
    echo "********************************************************************************"
    echo "ERROR: NDK Build path not set correctly. Update NDK path in $0 to build android binaries"
    echo "********************************************************************************"
fi

