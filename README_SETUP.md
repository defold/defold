# Engine setup

(Setup instructions for the editor [here](/editor/README.md)).

This guide focuses on the tool and platform sdk installation.

(Build instructions for the engine are found here [here](/README_BUILD.md)).

At the very minimum, you need to install the SDK for your host platform (Windows, macOS or Linux)

## Supported hosts + targets

Here is a table of our supported target platforms, and on which host platform you can build it:

|host↓  target→ | macOS | Linux | Windows | Android | iOS     | HTML5   | PS4/PS5 | Switch | XBox  |
|--------------|-------|-------|---------|---------|---------|---------|---------|--------|-------|
|macOS         | ✅    |       |         | ✅      | ✅      | ✅     |         |        |       |
|Linux         |       | ✅    |         | ✅      |         | ✅      |         |        |       |
|Windows (x64) |       |       | ✅      | ✅      |         |         | ✅      | ✅     | ✅    |


## Required Software

### Platform SDK

Our build system detects local installations of the platform SDK's.

*See more detailed [installation details](#required-software---platform-sdks) further down in this document.*

* macOS + iOS: [XCode](https://apps.apple.com/us/app/xcode/id497799835)
* Linux builds target Ubuntu 24.04 on x86_64 and arm64. They require Clang 20.1.8 or newer, as specified by `VERSION_LINUX_CLANG` in [build_tools/sdk.py](build_tools/sdk.py).
* Windows: [Visual Studio Community 2026](https://visualstudio.microsoft.com/vs) + Clang
* Android: [Android Studio](https://developer.android.com/studio)
* HTML5: [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html) - Set `EMSDK` environment variable to locate the local installation.
* Consoles: We detect the appropriate environment variables for each platform. We refer to each vendor's installation notes.

### CMake and Ninja

Install CMake 4.0 or newer and Ninja before running `install_ext` or building the engine. Check the versions on your path with `cmake --version` and `ninja --version`. The minimum CMake version is declared in the [top-level build file](CMakeLists.txt).

### Command prompt

Throughout our build instructions, we refer to commands that should be run in a shell.
While we try to be as vanilla as possible, on Windows we only use `git-bash`. See instructions below.

* macOS - Terminal is a builtin tool in macOS
* Linux - Terminal is a builtin tool in Linux

<details><summary>Windows...</summary><p>

* Windows - [Terminal](https://aka.ms/terminal) is a builtin tool in Windows.
  * It allows you to run different types of shells, like `git-bash`
  * *note*: We do not build from the regular Command prompt
  * [Git For Windows](https://gitforwindows.org) - Installs `Git` (required), and also `git-bash`.
    * `git-bash` is currently our recommended shell for windows. ´git-bash´ can install as a Terminal add on.
      * During install, if asked, select the option to not do any CR/LF conversion.
      * You can set this later using `git config --global core.autocrlf false`


</p></details>

#### Optional Setup - Command Prompt

<details><summary>Modified command cursor (macos/Linux)...</summary><p>

  It's useful to modify your command prompt to show the status of the repo you're in.
  E.g. it makes it easier to keep the git branches apart.

  You do this by editing the `PS1` variable in your shell. Put it in the recommended config for your system (e.g. `.zprofile` or `.bashrc`)
  Here's a very small improvement on the default prompt, whic shows you the time of the last command, as well as the current git branch name and its status:

  ```sh
  git_branch() {
      git branch 2> /dev/null | sed -e '/^[^*]/d' -e 's/* \(.*\)/(\1)/'
  }
  acolor() {
    [[ -n $(git status --porcelain=v2 2>/dev/null) ]] && echo 31 || echo 33
  }
  export PS1='\t \[\033[32m\]\w\[\033[$(acolor)m\] $(git_branch)\[\033[00m\] $ '
  ```

</p></details>


### Package managers

These are not strictly required, but helps install some of the software you need.

<details><summary>Windows...</summary><p>

* [winget](https://learn.microsoft.com/en-us/windows/package-manager/winget/) - Winget is a package installer that will help install various helper tools such as Python, Java, ripgrep etc. Winget is preinstalled on Windows.

</p></details>

<details><summary>macOS...</summary><p>

* [Homebrew](https://brew.sh) - Homebrew is a package mananger for macOS.

Once it is installed, you can install packages using

```sh
brew install <package_name>
```

</p></details>

<details><summary>Linux...</summary><p>

* `apt` - (alternatively name `apt-get`) is a package mananger for Linux. It is the default package manager and is installed by default.

Once it is installed, you can install packages using

```sh
apt install <package_name>
```


</p></details>


### Required Software - Java JDK 25

You can use a package manager or do a manual download and installation.

<details><summary>Windows...</summary><p>

Install [temurin jdk](https://adoptium.net/en-GB/installation/) using winget:

```sh
winget install --id EclipseAdoptium.Temurin.25.JDK -e
```

The JDK bin path is automatically added to PATH environment variable, but you need to sign out and sign in again for it to take effect.


</p></details>

<details><summary>Linux...</summary><p>
  
Install [temurin jdk](https://adoptium.net/en-GB/installation/) using `apt-get`:

```
> sudo apt-get install temurin-25-jdk
```

If you need to select the JDK explicitly on Linux, add its installation directory to `~/.bashrc`. For example, for Temurin on Ubuntu x86-64:

```sh
export JAVA_HOME=/usr/lib/jvm/temurin-25-jdk-amd64
export PATH="$JAVA_HOME/bin:$PATH"
```

After that, update the path by reloading the PATH variable:
```sh
source ~/.bashrc
```
</p></details>

<details><summary>macOS...</summary><p>

Install [temurin jdk](https://adoptium.net/en-GB/installation/) using `brew`:

```
> brew install --cask temurin@25
```

If you need to select JDK 25 explicitly, add these lines to `~/.zprofile` and run `source ~/.zprofile`.

```sh
export JAVA_HOME="$(/usr/libexec/java_home -v 25)"
export PATH="$JAVA_HOME/bin:$PATH"
```
</p></details>

<details><summary>Manual download...</summary><p>

Download and install the latest JDK 25 (25.0.4.1+1 or later) release from either of these locations:

* [Adoptium/Temurin](https://github.com/adoptium/temurin25-binaries/releases) - The Adoptium Working Group promotes and supports high-quality runtimes and associated technology for use across the Java ecosystem

</p></details>

Finally, verify that Java is installed and working:
```sh
> javac -version
```

### Required Software - Python 3.12+

You need a 64 bit [Python 3.12+](https://www.python.org/downloads/) version to build the engine and tools.

<details><summary>macOS...</summary><p>

You need to install a Python3 version from [Python downloads](https://www.python.org/downloads/).

Once Python has been installed you also need install certificates (for https requests):

```sh
"/Applications/Python 3.12/Install Certificates.command"
```
</p></details>

<details><summary>Windows...</summary><p>

Install Python using winget:

```sh
winget install -e --id Python.Python.3.12
```
</p></details>

<details><summary>Linux...</summary><p>

Linux comes with a preinstalled version of Python.

</p></details>

<details><summary>Manual installation...</summary><p>

Install an appropriate version from [https://www.python.org/downloads/](https://www.python.org/downloads/)

</p></details>

Finally, verify that Python 3 is installed and working:
```sh
> python -V
```

### Required Software - Git

Git is needed to work with our code base. It is used to push and pull code changes between the code repositories.

<details><summary>Windows...</summary><p>

This is not needed if you've installed `git-bash`

You can [download](https://git-scm.com/download/win) a command line version of Git.

During install, select the option to not do any CR/LF conversion.

You most likely want to set up working with ssh keys as well.

### SSH Keys

#### Using Git Gui

- Run Git GUI
- Help > Show SSH Key
- If you don't have an SSH Key, press Generate Key
- Add the public key to your Github profile
- You might need to run `start-ssh-agent` (in `C:\Program Files\Git\cmd`)


#### Command line

Alternatively, you can easily create your own key from command line:

```sh
$ ssh-keygen -t ed25519 -C "your_email@example.com"
# Copy the contents of the public file
$ cat ~/.ssh/id_ed25519.pub
# Add the public key to your Github profile (under the Setting tab on your github user profile)
# Test your new key:
$ ssh -T git@github.com
```

Now you should be able to clone the defold repo from a command prompt:

```sh
> git clone git@github.com:defold/defold.git
```

</p></details>

<details><summary>Linux...</summary><p>

You can install `git` using apt-get:

```sh
apt-get install git
```

</p></details>

<details><summary>macOS...</summary><p>

Git is installed with XCode, but you can also install `git` using brew:

```sh
brew install git
```

</p></details>

### Required Software - LLVM strip

Engine builds also build Bob Light. Bob and Bob Light prefer the host's
`llvm-strip` (`llvm-strip.exe` on Windows) on `PATH` to strip the native tools
they package. If it is unavailable, they use the host's bundled `strip_android`
from `./scripts/build.py install_ext`. No separate LLVM installation is needed
for Bob on macOS, Windows x86-64, or Linux x86-64.

Linux ARM64 has no bundled strip tool. Use the existing LLVM toolchain's
`llvm-strip` on `PATH`, or set `LLVM_STRIP` to its absolute executable path
(for example, `/usr/bin/llvm-strip-20`). Linux CI configures this automatically.

On any host, `LLVM_STRIP` explicitly overrides tool selection, including for
LLVM installations outside `PATH`. An invalid override fails the build.

### Required Software - Platform SDK's

Each platform requires SDK's and other tools (e.g. debuggers)

<details><summary>macOS/iOS...</summary><p>

#### XCode

We use [XCode](https://apps.apple.com/us/app/xcode/id497799835) for building and debugging macOS + iOS targets.

While `XCode` is available from the App Store, we recommend logging into your Apple Developer account and downloading it manually from [More Downloads](https://developer.apple.com/download/all/).

After downloading XCode, you also need to install the `Command line tools`:
```sh
xcode-select --install
```

Once installed, verify the installation with
```sh
defold$ ./scripts/build.py check_sdk --verbose
```

</p></details>

<details><summary>Windows...</summary><p>

#### Visual C++ 2026 Community

[Download](https://visualstudio.microsoft.com/vs/) the Visual Studio Community 2026 version or use the Professional or Enterprise version if you have the proper licence.

* When installing, in the "Workloads" tab, select the "Desktop Development with C++"

* We also require Clang and MFC/ATL libraries:
  * In Visual Studio Installer, under Individual components, select *C++ Clang Compiler for Windows*, *MSBuild support for LLVM (clang-cl) toolset*, *C++ ATL for x64/x86 (MSVC v14.50)* and *C++ MFC for x64/x86 (MSVC v14.50)*.

  * Add clang to your PATH. For a default installation, the path to add will likely be C:\Program Files\Microsoft Visual Studio\2026\Community\VC\Tools\Llvm\bin

* There is also an optional 3rd party git client.

Once installed, verify the installation with
```sh
defold$ ./scripts/build.py check_sdk --verbose
```

</p></details>

<details><summary>Linux...</summary><p>

  There is no single "sdk" to install, but a list of libraries that are needed for development.

  **Development files**
  * **libxi-dev** - X11 Input extension library
  * **libxext-dev** - X11 Miscellaneous extensions library
  * **libwayland-dev**, **libxkbcommon-dev**, **libdecor-0-dev** - Wayland client, keyboard input, and window decoration headers
  * **libgl1-mesa-dev** - OpenGL development files
  * **libcurl4-openssl-dev** - Development files and documentation for libcurl
  * **uuid-dev** - Universally Unique ID library
  * **libopenal-dev** - Software implementation of the OpenAL audio API
  * **libxcursor-dev** and **libxinerama-dev** - X11 cursor and multi-display development files

  **Tools**
  * **build-essential** - Compilers
  * **autoconf** - Automatic configure script builder
  * **automake** - Tool for generating GNU Standards-compliant Makefiles
  * **libtool** - Generic library support script

  Download and install using `apt-get`:

  ```sh
  apt-get install \
          autoconf \
          automake \
          build-essential \
          libssl-dev \
          libtool \
          libxi-dev \
          libx11-xcb-dev \
          libxrandr-dev \
          libwayland-dev libxkbcommon-dev libdecor-0-dev \
          libegl-dev libgles-dev libvulkan-dev \
          libopenal-dev \
          libgl1-mesa-dev \
          libglw1-mesa-dev \
          libxcursor-dev \
          libxinerama-dev \
          openssl \
          uuid-dev \
          xvfb
  ```

Once installed, verify the installation with
```sh
defold$ ./scripts/build.py check_sdk --verbose
```

The [Linux CI setup](ci/ci.py) lists the packages used to build and run the tests on Ubuntu.

</p></details>

<details><summary>Android...</summary><p>

There are two options:

* Download and install [Android Studio](https://developer.android.com/studio).

* Set the `ANDROID_HOME` environment variable
  * E.g. `ANDROID_HOME=/path/to/android/sdk`

Once installed, verify the installation with
```sh
defold$ ./scripts/build.py check_sdk --verbose --platform=arm64-android
```

</p></details>

<details><summary>HTML5...</summary><p>

* Install [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html)
* Set `EMSDK` environment variable to locate the local installation.
  * Use the SDK version specified by `EMSCRIPTEN_VERSION_STR` in [build_tools/sdk.py](build_tools/sdk.py).

Once installed, verify the installation with
```sh
defold$ ./scripts/build.py check_sdk --verbose --platform=wasm-web
```

</p></details>


<details><summary>Consoles...</summary><p>

For each console we detect the appropriate environment variables used by each platform. We refer to each vendor's installation notes for their SDK's.

Once installed, verify the installation with
```sh
defold$ ./scripts/build.py check_sdk --verbose --platform=...
```

</p></details>

<details><summary>Extender packages...</summary><p>

*NOTE: this is not required to build the engine locally!*

In order to build Extender images locally, you need access to prepackaged SDK's for each platform.

Due to licensing restrictions **the SDKs are not distributed with Defold**. You need to provide these from a URL accessible by your local machine so that `build.py` and the `install_sdk` command can download and unpack them.

__In order to simplify this process we provide scripts to download and package the SDKs__ [Read more about this process here](/scripts/package/README.md).

The path to the SDKs can either be passed to `build.py` using the `--package-path` option or by setting the `DM_PACKAGES_URL` environment variable.

</p></details>


---

## Optional Software

These tools are generally not needed for a regular build.

<details><summary>Details...</summary><p>

### Optional Software - zipmerge

`zipmerge` is an optional tool from [libzip](https://libzip.org/) used by the `build_sdk` command to merge platform SDK zip archives. If `zipmerge` is not installed, the build falls back to the Python implementation.

<details><summary>macOS...</summary><p>

Install `libzip` using Homebrew:

```sh
brew install libzip
```

</p></details>

<details><summary>Linux...</summary><p>

On Ubuntu/Debian, install the `zipmerge` package:

```sh
sudo apt-get update
sudo apt-get install zipmerge
```

</p></details>

<details><summary>Windows...</summary><p>

Install [MSYS2](https://www.msys2.org/), then install `libzip` from the UCRT64 shell:

```sh
pacman -S mingw-w64-ucrt-x86_64-libzip
```

Make sure the MSYS2 UCRT64 `bin` folder, typically `C:\msys64\ucrt64\bin`, is available on your PATH when running the build.

</p></details>

Verify the installation:

```sh
zipmerge -h
```

### Optional Software - DotNet 9

In order to build and test the csharp languange bindings locally, you need to install DotNet 9.

<details><summary>Install...</summary><p>

There are a few ways to install the DotNet sdk:

* Install via https://dotnet.microsoft.com/en-us/download/dotnet/9.0
* Install via your package manager
  * macOS: `brew search dotnet`
  * Linux: `apt-get install dotnet`
  * Windows: `winget install Microsoft.DotNet.SDK.9`

* Install via [dotnet-install.sh](https://learn.microsoft.com/en-us/dotnet/core/tools/dotnet-install-script):

  <details><summary>Linux/macOS...</summary><p>

  Bash:
  ```sh
  > chmod +x ./dotnet-install.sh
  > ./dotnet-install.sh --channel 9.0
  ```

  </p></details>

  <details><summary>Windows...</summary><p>

  PowerShell (Windows):
  ```sh
  > ./dotnet-install.ps1 -Channel 9.0
  ```
  </p></details>

</p></details>


## Additional Software for external libraries

The commands below install the required build tools together with the download and patch tools used by external package scripts. Check that your package manager provides CMake 4.0 or newer.

* **curl** for downloading files
* **wget** for downloading files
* **cmake** and **ninja** for engine and external library builds
* **patch** for patching when building external projects

<details><summary>macOS...</summary><p>

  ```sh
  brew install wget curl cmake ninja patch
  ````

</p></details>

<details><summary>Linux...</summary><p>

  ```sh
  sudo apt-get install wget curl cmake ninja-build patch
  ```

  If `cmake --version` reports a version below 4.0, install a [CMake binary release](https://cmake.org/download/) for your architecture and put its `bin` directory first on `PATH`.

</p></details>


<details><summary>Windows...</summary><p>

  In powershell or bash:
  ```sh
  winget install wget curl Kitware.CMake Ninja-build.Ninja GnuWin32.Patch
  ```

</p></details>


## Optional Software - [ccache](https://ccache.samba.org/manual.html)

This is an optional tool to help speed up building the code by caching the results.

<details><summary>macOS...</summary><p>

  ```sh
  > brew install ccache
  ```

  Configure `ccache` by running ([source](https://ccache.samba.org/manual.html))

  ```sh
  > ccache --max-size=5G
  ```

</p></details>

<details><summary>Linux...</summary><p>

  ```sh
  > apt-get install ccache
  ```

  Configure `ccache` by running ([source](https://ccache.samba.org/manual.html))

  ```sh
  > ccache --max-size=5G
  ```

</p></details>

<details><summary>Windows...</summary><p>

  In powershell:
  ```sh
  > winget install ccache
  ```

  Configure `ccache` by running ([source](https://ccache.samba.org/manual.html))

  ```sh
  > ccache --max-size=5G
  ```

</p></details>


## Optional Software

These are _rarely_ used by developers in our build setup.
They're mainly used to help unpack some archives and sync source code in a pl

* **7z** - for extracting (e.g. android archives and binaries)
* **dos2unix** tool to convert line endings of certain source files (e.g. when building files in `external/bullet3d`)


<details><summary>macOS...</summary><p>

  ```sh
  brew install 7z dos2unix
  ````

</p></details>

<details><summary>Linux...</summary><p>

  ```sh
  apt-get install 7z
  ````

</p></details>


<details><summary>Windows...</summary><p>

  In powershell:
  ```sh
  winget install 7z dos2unix
  ````

</p></details>

</p></details> <!-- Optional Software -->


---

## Alternative host systems

It is sometimes possible to cross compile to other systems.

### Build Linux from Windows using WSL (Windows Subsystem for Linux)

<details><summary>Details...</summary><p>

Set up the Linux toolchain inside your WSL distribution using the [required software](#required-software) listed above. Run the Linux build commands from that shell.

### Git clone into a mounted folder

In order to get the proper username of your files, we need to setup WSL for this.
Otherwise the git clone won't work in a mounted C: drive folder.

Open (or create) the config file:
```
sudo nano /etc/wsl.conf
```

Add these lines:
```
[automount]
options = "metadata"
```

And restart your WSL session


### X11

If your distribution uses an external X server, set `DISPLAY` to its address before running graphical tests.

A popular choice is [VCXSRV](https://sourceforge.net/projects/vcxsrv/)
</p></details>


### Build Linux from macOS using Docker

<details><summary>Details...</summary><p>

Build the [Ubuntu 24.04 Docker image](scripts/docker/README.md) for both Linux architectures.
```sh
./scripts/docker/build.sh
```

Start the container from the repository root and set up the engine build inside it.
By default, the container runs on your host's architecture.

```sh
cd <defold root>
./scripts/docker/run.sh
./scripts/build.py shell
./scripts/build.py install_ext
...
```

</p></details>
