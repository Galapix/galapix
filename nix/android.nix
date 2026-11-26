# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
{ pkgs, version, versionCode, abis }:
let
  ndkVersion = "29.0.14206865";
  buildToolsVersion = "35.0.0";
  compilePlatform = "35";
  sdk = (pkgs.androidenv.composeAndroidPackages {
    platformVersions = [ compilePlatform ];
    buildToolsVersions = [ buildToolsVersion ];
    includeNDK = true;
    inherit ndkVersion;
  }).androidsdk;
  suffix = pkgs.lib.optionalString (builtins.length abis == 1) "-${builtins.head abis}";
  apk = pkgs.stdenvNoCC.mkDerivation {
    pname = "galapix-android${suffix}";
    inherit version;
    src = pkgs.lib.cleanSource ../.;
    nativeBuildInputs = with pkgs; [ cmake ninja pkg-config jdk17 zip sdk librsvg ];
    dontConfigure = true;
    dontPatchELF = true;
    dontStrip = true;
    buildPhase = ''
      runHook preBuild
      export ANDROID_HOME=${sdk}/libexec/android-sdk
      export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/${ndkVersion}"
      build_tools="$ANDROID_HOME/build-tools/${buildToolsVersion}"
      android_jar="$ANDROID_HOME/platforms/android-${compilePlatform}/android.jar"
      mkdir -p sdl apk classes assets/icons/hicolor/24x24/actions
      cp -r ${pkgs.sdl3.src}/. sdl/
      for abi in ${pkgs.lib.concatStringsSep " " abis}; do
        cmake -S sdl -B "sdl-$abi" -G Ninja \
          -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
          -DANDROID_ABI="$abi" -DANDROID_PLATFORM=21 -DANDROID_STL=c++_shared \
          -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PWD/sdl-install-$abi" \
          -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF
        cmake --build "sdl-$abi" --target install --parallel "$NIX_BUILD_CORES"
        cmake -S . -B "galapix-$abi" -G Ninja \
          -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
          -DANDROID_ABI="$abi" -DANDROID_PLATFORM=21 -DANDROID_STL=c++_shared \
          -DCMAKE_BUILD_TYPE=Release -DPROJECT_VERSION_FULL="${version}" \
          -Dnlohmann_json_DIR="${pkgs.nlohmann_json}/share/cmake/nlohmann_json" \
          -DSDL3_DIR="$PWD/sdl-install-$abi/lib/cmake/SDL3" \
          -DGALAPIX_GLM_INCLUDE_DIR="${pkgs.glm}/include" -DSTB_INCLUDE_DIR="${pkgs.stb}/include/stb"
        cmake --build "galapix-$abi" --target galapix_builtin --parallel "$NIX_BUILD_CORES"
        mkdir -p "apk/lib/$abi"
        case "$abi" in
          armeabi-v7a) triple=arm-linux-androideabi ;;
          arm64-v8a) triple=aarch64-linux-android ;;
          x86_64) triple=x86_64-linux-android ;;
        esac
        sysroot="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/sysroot"
        cp "galapix-$abi/libmain.so" "$sysroot/usr/lib/$triple/libc++_shared.so" "apk/lib/$abi/"
        cp -L "sdl-install-$abi/lib/libSDL3.so" "apk/lib/$abi/"
      done

      cp galapix-${builtins.head abis}/share/galapix/icons/hicolor/24x24/actions/*.png assets/icons/hicolor/24x24/actions/
      find sdl/android-project/app/src/main/java mk/android/java -name '*.java' > java-sources
      javac -encoding UTF-8 --release 8 -classpath "$android_jar" -d classes @java-sources
      find classes -name '*.class' > class-files
      "$build_tools/d8" --lib "$android_jar" --min-api 21 --output apk @class-files
      "$build_tools/aapt" package -f -M mk/android/AndroidManifest.xml -S mk/android/res -A assets -I "$android_jar" \
        --version-code ${toString versionCode} --version-name "${version}" -F apk/unsigned.apk
      (cd apk && zip -q -r unsigned.apk classes.dex lib)
      "$build_tools/zipalign" -f 4 apk/unsigned.apk apk/aligned.apk
      "$build_tools/apksigner" sign --ks mk/android/keystore/debug.keystore \
        --ks-key-alias androiddebugkey --ks-pass pass:android --key-pass pass:android \
        --out apk/galapix.apk apk/aligned.apk
      "$build_tools/apksigner" verify --min-sdk-version 21 apk/galapix.apk
      runHook postBuild
    '';
    installPhase = ''
      mkdir -p "$out"
      cp apk/galapix.apk "$out/"
    '';
  };
in {
  inherit apk;
  installer = {
    type = "app";
    program = toString (pkgs.writeShellScript "install-android-galapix${suffix}" ''
      exec ${pkgs.android-tools}/bin/adb install -r ${apk}/galapix.apk
    '');
  };
}
