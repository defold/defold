#!/usr/bin/env bash
# Packages the NDK's llvm-strip as bob's "strip_android" tool. Bob uses it to strip the Android
# engine and native extension libraries when bundling with --strip-executable.
#
# llvm-strip reads every Android ABI, so a single tool covers armv7/arm64/x86_64.
#
# USAGE: (linux and windows package from any host, darwin needs macOS for lipo)
# ./package_android_strip.sh linux
# ./package_android_strip.sh windows
# ./package_android_strip.sh darwin

set -e

script_dir=$(cd "$(dirname "$0")" && pwd)
eval "$(python3 "$script_dir/../../build_tools/set_sdk_vars.py" ANDROID_NDK_VERSION)"
ANDROID_NDK=android-ndk-r${ANDROID_NDK_VERSION}

HOST=$1
if [ "$HOST" == "" ]; then
	HOST=`uname | tr '[:upper:]' '[:lower:]'`
else
	shift
fi

case ${HOST} in
	linux)   PLATFORMS="x86_64-linux" ;;
	windows) PLATFORMS="x86_64-win32" ;;
	darwin)  PLATFORMS="x86_64-macos arm64-macos" ;;
	*) echo "Unsupported host '${HOST}'. Use one of: linux, windows, darwin"; exit 1 ;;
esac

# The Windows tool loads this DLL from Bob's libexec directory.
COMPANIONS=""
if [ "${HOST}" == "windows" ]; then
    COMPANIONS="bin/libwinpthread-1.dll"
fi

ANDROID_NDK_FILENAME=${ANDROID_NDK}-${HOST}.zip
ANDROID_NDK_URL=https://dl.google.com/android/repository/${ANDROID_NDK_FILENAME}

PWD=`pwd`
TARGET_PATH=${PWD}/local_sdks
TMP=${TARGET_PATH}/_tmpdir/$HOST

if [ ! -e "${TMP}" ]; then
	mkdir -p ${TMP}
fi

# The NDK ships llvm-strip as a symlink to llvm-objcopy on some hosts, so both are needed for the
# `cp -L` below to resolve. LLVM dispatches on argv[0] and accepts any name whose stem ends in
# "strip", or is followed by a non alphanumeric character, so the tool still behaves as llvm-strip
# once renamed to strip_android.
NDK_PREBUILT=${ANDROID_NDK}/toolchains/llvm/prebuilt/${HOST}-x86_64
NDK_BIN=${NDK_PREBUILT}/bin

UNPACK="${NDK_BIN}/llvm-strip* ${NDK_BIN}/llvm-objcopy* ${NDK_PREBUILT}/AndroidVersion.txt"
for COMPANION in ${COMPANIONS}; do
	UNPACK="${UNPACK} ${NDK_PREBUILT}/${COMPANION}"
done

if [ ! -e "${TMP}/${ANDROID_NDK_FILENAME}" ]; then
    curl -fL --retry 3 "${ANDROID_NDK_URL}" -o "${TMP}/${ANDROID_NDK_FILENAME}.part"
    mv "${TMP}/${ANDROID_NDK_FILENAME}.part" "${TMP}/${ANDROID_NDK_FILENAME}"
fi
(cd ${TMP} && unzip -q -o ${ANDROID_NDK_FILENAME} ${UNPACK})

# Name the package after the LLVM version the NDK is built around. Read it from the NDK rather
# than running the tool, which is a foreign host binary when cross packaging.
LLVM_VERSION=`head -n 1 ${TMP}/${NDK_PREBUILT}/AndroidVersion.txt`
if [ "${LLVM_VERSION}" == "" ]; then
	echo "Unable to determine the LLVM version of ${ANDROID_NDK}"
	exit 1
fi

EXE_SUFFIX=
if [ "${HOST}" == "windows" ]; then
	EXE_SUFFIX=.exe
fi

for PLATFORM in ${PLATFORMS}; do
	PACKAGE=strip_android-${LLVM_VERSION}-${PLATFORM}
	STAGE=${TMP}/_stage/${PLATFORM}
	BIN=${STAGE}/bin/${PLATFORM}

	rm -rf ${STAGE}
	mkdir -p ${BIN}

	# -L so a symlinked llvm-strip is copied as the binary it points at
	cp -L ${TMP}/${NDK_BIN}/llvm-strip${EXE_SUFFIX} ${BIN}/strip_android${EXE_SUFFIX}

	for COMPANION in ${COMPANIONS}; do
		cp -L ${TMP}/${NDK_PREBUILT}/${COMPANION} ${BIN}/
	done

	# The darwin NDK ships a universal binary, keep the packages thin like the tools next to them
	if [ "${HOST}" == "darwin" ]; then
		ARCH=`echo ${PLATFORM} | cut -d'-' -f1`
		lipo -thin ${ARCH} ${BIN}/strip_android -output ${BIN}/strip_android.thin
		mv ${BIN}/strip_android.thin ${BIN}/strip_android
	fi

	chmod 755 ${BIN}/strip_android${EXE_SUFFIX}

	echo "Creating archive" ${TARGET_PATH}/${PACKAGE}.tar.gz
	(cd ${STAGE} && COPYFILE_DISABLE=1 tar -czf ${TARGET_PATH}/${PACKAGE}.tar.gz .)
done
