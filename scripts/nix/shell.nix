{
  pkgs ? import <nixpkgs> { },
}:

let
  jdk = pkgs.openjdk25;
  nativeLibs = pkgs.lib.optionals pkgs.stdenv.hostPlatform.isLinux [
    pkgs.glib
    pkgs.libGL
    pkgs.libdrm
    pkgs.libgbm
    pkgs.libx11
    pkgs.libxcursor
    pkgs.libxext
    pkgs.libxi
    pkgs.libxinerama
    pkgs.libxrandr
    pkgs.libxtst
    pkgs.libxxf86vm
    pkgs.openal
  ];
in
pkgs.mkShell {
  buildInputs =
    nativeLibs
    ++ (with pkgs; [
      clang
      cmake
      git
      ninja
      jdk
      pkg-config

      (leiningen.override { jdk = jdk; })
      (python313.withPackages (
        ps: with ps; [
          pip
          virtualenv
        ]
      ))
    ]);

  shellHook = ''
    export DEFOLD_NIX_SHELL=1
    export CC=clang
    export CXX=clang++
    export JAVA_HOME="${jdk.home}"
    export DEFOLD_NIX_LD_LIBRARY_PATH=${pkgs.lib.makeLibraryPath (nativeLibs ++ [ jdk.home ])}
    export LD_LIBRARY_PATH=$DEFOLD_NIX_LD_LIBRARY_PATH''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
  '';
}
