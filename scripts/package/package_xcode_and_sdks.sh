#! /usr/bin/env bash
# Note: I wasn't able to rename the top folder when packaging, since it messed up symlinks (also the packages became unnecessarily bloated)

# Note 2: Due to the MacOS file resource links, packing using the built-in ´tar´ command is not advised.
# Instead, we recommend using ´gnu-tar`: https://formulae.brew.sh/formula/gnu-tar

# You can unpack the tar files and prettify them in one go
# $ mkdir iPhoneOS12.1.sdk && tar xf ../new_packages/iPhoneOS12.1.sdk.tar.gz -C iPhoneOS12.1.sdk --strip-components 1

# Original command lines:
# $ (cd /Applications/Xcode.app/Contents/Developer/Platforms/iPhoneOS.platform/Developer/SDKs && tar zcf ~/work/defold/footest/iPhoneOS12.1.sdk.tar.gz iPhoneOS.sdk)

set -e

TARGET_DIR="$(pwd)/local_sdks"

XCODE_CONTENTS="$(cd "$(/usr/bin/xcode-select -p)/.." && pwd)"
PLATFORMS="$XCODE_CONTENTS/Developer/Platforms"
XCODE="$XCODE_CONTENTS/Developer/Toolchains"

VERBOSE=

if [ ! -d "$TARGET_DIR" ]; then
    mkdir -p "$TARGET_DIR"
fi

# E.g. make_archive ./iPhoneOS.sdk ./iPhoneOS12.1.sdk -> ${TARGET_DIR}/iPhoneOS12.1.sdk.tar.gz
function make_archive() {
    local src=$1
    local tgtname=$(basename $2)
    local srcname=$(basename $1)
    shift
    shift
    local archive=${TARGET_DIR}/${tgtname}.tar.gz
    if [ ! -e "$archive" ]; then
        echo Packaging ${src} to ${archive}

        local tarflags=-cz
        if [ "${VERBOSE}" != "" ]; then
            tarflags=${tarflags}v
        fi

        echo EXTRA ARGS: $@
        echo tar ${tarflags} $@ -f ${archive} ${src}
        tar ${tarflags} $@ -f ${archive} ${src}
    else
        echo "Found existing $archive"
    fi
}

function package_platform() {
    local platform=$1
    pushd $PLATFORMS/${platform}.platform/Developer/SDKs/
    # Pick the symlink with the most version components, e.g. MacOSX27.0.sdk over MacOSX27.sdk
    PLATFORM_SYMLINK=$(find . -iname "${platform}*" -maxdepth 1 -type l | awk -F'.' '{print NF, $0}' | sort -rn | head -1 | cut -d' ' -f2-)
    PLATFORM_FOLDER=$(readlink ${PLATFORM_SYMLINK})

    EXTRA_ARGS=""

    echo FOUND $PLATFORM_SYMLINK "->" $PLATFORM_FOLDER
    make_archive $PLATFORM_FOLDER $PLATFORM_SYMLINK ${EXTRA_ARGS}
    popd
}

function package_xcode() {
    local host_platform=$2
    local folder=$(find $XCODE -iname "Xcode*" -maxdepth 1 -type d)
    # split XcodeDefault.xctoolchain -> (XcodeDefault, xctoolchain)
    local _name=$(basename $folder)
    local name=${_name%%.*}
    local namesuffix=${_name#*.}
    echo SPLIT  $name  " and " $namesuffix
    local version=$(/usr/bin/xcodebuild -version | grep -e "Xcode" | awk '{print $2}')
    local target=${name}${version}.${namesuffix}.${host_platform}

    inner_folder_name=${name}${version}.toolchain
    intermediate_folder=$(pwd)/XcodeIntermediate
    rm -rf $intermediate_folder
    mkdir -p $intermediate_folder/$inner_folder_name

    echo "Copy llbuild.framework to $intermediate_folder/$inner_folder_name/SharedFrameworks/"
    mkdir -p $intermediate_folder/$inner_folder_name/SharedFrameworks/llbuild.framework
    cp -R $XCODE_CONTENTS/SharedFrameworks/llbuild.framework/ $intermediate_folder/$inner_folder_name/SharedFrameworks/llbuild.framework

    mkdir -p $intermediate_folder/$inner_folder_name/Developer/Toolchains
    cp -R $XCODE/$_name $intermediate_folder/$inner_folder_name/Developer/Toolchains

    # The macro plugins of the SDK frameworks (e.g. SwiftUIMacros for @State) live in the
    # platform folders of Xcode, where swiftc doesn't look for an SDK outside of Xcode.app.
    # Extender passes them with -plugin-path. Simulators use the plugins of the device platform.
    for platform in iPhoneOS MacOSX; do
        local plugins=Platforms/${platform}.platform/Developer/usr/lib/swift/host/plugins
        echo "Copy ${platform} Swift macro plugins to $intermediate_folder/$inner_folder_name/Developer/$plugins"
        mkdir -p $intermediate_folder/$inner_folder_name/Developer/$plugins
        cp -R $XCODE_CONTENTS/Developer/$plugins/ $intermediate_folder/$inner_folder_name/Developer/$plugins
    done

    link_name=${name}${version}.${namesuffix}
    ln -s $inner_folder_name/Developer/Toolchains/$_name $intermediate_folder/$link_name

    echo FOUND ${XCODE}/${_name} "->" ${target}

    pushd $intermediate_folder/

    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift/watchos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift/watchsimulator ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift/appletvos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift/appletvsimulator ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.0/watchos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.0/watchsimulator ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.0/appletvos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.0/appletvsimulator ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.5/watchos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.5/watchsimulator ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.5/appletvos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-5.5/appletvsimulator ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-6.2/watchos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-6.2/watchsimulator ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-6.2/appletvos ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/swift-6.2/appletvsimulator ${EXTRA_ARGS}"

    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/Developer/Platforms ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/sourcekitd.framework ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/lib/sourcekitdlnProc.framework ${EXTRA_ARGS}"
    EXTRA_ARGS="--exclude=$inner_folder_name/Developer/Toolchains/${_name}/usr/metal ${EXTRA_ARGS}"
    make_archive ./ ${target} ${EXTRA_ARGS}
    popd
    rm -rf $intermediate_folder
}

package_platform "iPhoneOS"
package_platform "iPhoneSimulator"
package_platform "MacOSX"

package_xcode "XcodeDefault" "darwin"

echo "PACKAGES"
ls -la ${TARGET_DIR}/*.gz

