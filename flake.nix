{
  description = "An image viewer for large image collections";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs?ref=nixos-unstable";
    flake-utils.url = "github:numtide/flake-utils";

    # All libraries (geomcpp, logmich, priocpp, sexp-cpp,
    # strutcpp, xdgcpp, surfcpp, babyxml, uitest, wst, thumtoo) are
    # vendored as git subtrees in external/ and built with CMake
    # add_subdirectory(), see AGENTS.md.
  };

  outputs = { self, nixpkgs, flake-utils }:
    flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = nixpkgs.legacyPackages.${system};
        # thumtoo's lib (mkBuildInputs, pinMupdf) from the vendored
        # flake.nix, its outputs function is evaluated directly as
        # external/ is no flake input. lib uses none of the inputs
        # except nixpkgs.
        thumtooLib = ((import ./external/thumtoo/flake.nix).outputs {
          self = { };
          inherit nixpkgs;
          benchtoo = null;
        }).lib;
        # MuPDF ≥ 1.28 — same pin as biltoo / thumtoo.lib.pinMupdf.
        pkgsForThumtoo = pkgs // { mupdf = thumtooLib.pinMupdf pkgs; };
        # Same pkg-config deps as standalone thumtoo (libunarr, mupdf, …).
        thumtooBuildInputs = thumtooLib.mkBuildInputs pkgsForThumtoo;
        # Match biltoo: VERSION file + flake revCount/shortRev (not git-describe).
        versionBase = nixpkgs.lib.strings.removeSuffix "\n" (builtins.readFile ./VERSION);
        gitRev = "${self.shortRev or self.dirtyShortRev or "dirty"}";
        isDev = nixpkgs.lib.strings.hasInfix "-dev" versionBase;
        version =
          if isDev then
            "${versionBase}.${toString (self.revCount or 0)}+g${gitRev}"
          else
            versionBase;
        androidArgs = {
          pkgs = import nixpkgs {
            inherit system;
            config.allowUnfree = true;
            config.android_sdk.accept_license = true;
          };
          inherit version;
          versionCode = self.revCount or 1;
        };
        androidAbis = [ "armeabi-v7a" "arm64-v8a" "x86_64" ];
        android = import ./nix/android.nix (androidArgs // { abis = androidAbis; });
        androidByAbi = pkgs.lib.genAttrs androidAbis
          (abi: import ./nix/android.nix (androidArgs // { abis = [ abi ]; }));
      in rec {
        packages = rec {
          default = galapix;

          galapix = pkgs.stdenv.mkDerivation {
            pname = "galapix";
            inherit version;

            src = nixpkgs.lib.cleanSource ./.;

            enableParallelBuilding = true;

            doCheck = false;

            postInstall = ''
              wrapProgram "$out/bin/galapix" \
                --set GALAPIX_DATADIR "$out/share/galapix"
            '';

            cmakeFlags = [
              # "-DBUILD_TESTS=ON"
              "-DBUILD_BENCHMARKS=ON"
              "-DWITH_THUMTOO=ON"
              "-DUSE_OPENGLES2=ON"
              "-DPROJECT_VERSION_FULL=${version}"
              # SQLiteCpp ships a deprecation note on SQLite::SQLite3 (upstream).
              "-Wno-dev"
            ];

            nativeBuildInputs = with pkgs; [
              cmake
              pkg-config
              makeWrapper
              librsvg # rsvg-convert for tool icons SVG→PNG
            ];

            buildInputs = with pkgs; [
              # Removed (unused by Galapix sources): entt, python3, libmhash, jsoncpp
              gbenchmark
              glm
              gtest
              libjpeg
              libpng
              mesa

              sdl3
              sdl3-image
              freetype # wstdisplay fonts
              curl
              # GLES2 path (USE_OPENGLES2=ON): libGL (glvnd) provides libGLESv2.
              # Desktop OpenGL / GLU are optional via CMake USE_OPENGLES2=OFF.
              libGL
              # libexif: no direct Galapix refs; surf is built with WITH_EXIF=OFF
              libspnav

              # Silence pkg-config noise from nested probes (biltoo does the same).
              systemd
            ]
            # thumtoo (via add_subdirectory): same deps as standalone thumtoo
            # (sqlite, vips, jxl, archive, poppler, pinned mupdf, djvu, …).
            ++ thumtooBuildInputs;
          };
        } // pkgs.lib.optionalAttrs (system == "x86_64-linux") ({
          galapix-android = android.apk;
        } // pkgs.lib.mapAttrs' (abi: build: pkgs.lib.nameValuePair "galapix-android-${abi}" build.apk) androidByAbi);

        apps = rec {
          default = galapix;

          galapix = flake-utils.lib.mkApp {
            drv = packages.galapix;
            exePath = "/bin/galapix";
          };

        } // pkgs.lib.optionalAttrs (system == "x86_64-linux") ({
          install-android-galapix = android.installer;
        } // pkgs.lib.mapAttrs' (abi: build: pkgs.lib.nameValuePair "install-android-galapix-${abi}" build.installer) androidByAbi);

        # Out-of-tree debug workflow (see biltoo-style helpers).
        devShells.default =
          let
            galapixDevPreamble = ''
              set -euo pipefail
              if [ -z "''${GALAPIX_SOURCE:-}" ]; then
                echo "$0: GALAPIX_SOURCE is not set (enter the shell with: nix develop)" >&2
                exit 1
              fi
              GALAPIX_BUILD_DIR="''${GALAPIX_BUILD_DIR:-/tmp/galapix-build}"
              # thumtoo source for -DTHUMTOO_DIR: the vendored git subtree
              # external/thumtoo, or THUMTOO_SOURCE_DIR to build against
              # another checkout
              THUMTOO_DIR="''${THUMTOO_SOURCE_DIR:-$GALAPIX_SOURCE/external/thumtoo}"
            '';
            galapixConfigure = pkgs.writeShellScriptBin "galapix-configure" (
              galapixDevPreamble
              + ''
                cmake -S "$GALAPIX_SOURCE" -B "$GALAPIX_BUILD_DIR" -G Ninja \
                  -DCMAKE_BUILD_TYPE="''${CMAKE_BUILD_TYPE:-Debug}" \
                  -DWARNINGS=ON \
                  -DWERROR=ON \
                  -DBUILD_BENCHMARKS=OFF \
                  -DWITH_THUMTOO=ON \
                  -DTHUMTOO_DIR="$THUMTOO_DIR" \
                  -Wno-dev
              ''
            );
            galapixBuild = pkgs.writeShellScriptBin "galapix-build" (
              galapixDevPreamble
              + ''
                need_configure=0
                if [ ! -f "$GALAPIX_BUILD_DIR/build.ninja" ] && [ ! -f "$GALAPIX_BUILD_DIR/Makefile" ]; then
                  need_configure=1
                else
                  # Pick up a different/local thumtoo tree without a manual reconfigure.
                  cached=""
                  if [ -f "$GALAPIX_BUILD_DIR/CMakeCache.txt" ]; then
                    cached="$(sed -n 's/^THUMTOO_DIR:PATH=//p' "$GALAPIX_BUILD_DIR/CMakeCache.txt" | head -1)"
                  fi
                  if [ "$cached" != "$THUMTOO_DIR" ]; then
                    echo "galapix-build: THUMTOO_DIR changed ($cached -> $THUMTOO_DIR); reconfiguring" >&2
                    need_configure=1
                  fi
                fi
                if [ "$need_configure" -eq 1 ]; then
                  galapix-configure || exit 1
                fi
                cmake --build "$GALAPIX_BUILD_DIR" "$@"
              ''
            );
            # Product binary is `galapix`
            galapixRun = pkgs.writeShellScriptBin "galapix-run" (
              galapixDevPreamble
              + ''
                galapix-build || exit 1
                bin="$GALAPIX_BUILD_DIR/galapix"
                if [ ! -x "$bin" ]; then
                  echo "galapix-run: $bin missing after build" >&2
                  exit 1
                fi
                echo "galapix-run: THUMTOO_DIR=$THUMTOO_DIR" >&2
                export GALAPIX_DATADIR="''${GALAPIX_DATADIR:-$GALAPIX_BUILD_DIR/share/galapix}"
                if [ ! -d "$GALAPIX_DATADIR/icons/hicolor/24x24/actions" ]; then
                  echo "galapix-run: icons missing under $GALAPIX_DATADIR (galapix_icons target?)" >&2
                  exit 1
                fi
                # No exec: return to interactive shell when typed by hand.
                "$bin" "$@"
              ''
            );
            galapixRunGdb = pkgs.writeShellScriptBin "galapix-run-gdb" (
              galapixDevPreamble
              + ''
                galapix-build || exit 1
                bin="$GALAPIX_BUILD_DIR/galapix"
                if [ ! -x "$bin" ]; then
                  echo "galapix-run-gdb: $bin missing after build" >&2
                  exit 1
                fi
                if ! command -v gdb >/dev/null 2>&1; then
                  echo "galapix-run-gdb: gdb not found (should be in the nix develop shell)" >&2
                  exit 1
                fi
                export GALAPIX_DATADIR="''${GALAPIX_DATADIR:-$GALAPIX_BUILD_DIR/share/galapix}"
                gdb --args "$bin" "$@"
              ''
            );
          in
          pkgs.mkShell {
            inputsFrom = [ packages.galapix ];
            packages = (with pkgs; [
              cmake
              ninja
              gdb
              pkg-config
              librsvg
            ]) ++ [
              galapixConfigure
              galapixBuild
              galapixRun
              galapixRunGdb
            ];
            CMAKE_BUILD_TYPE = "Debug";
            shellHook = ''
              export GALAPIX_SOURCE="$PWD"
              export GALAPIX_BUILD_DIR="''${GALAPIX_BUILD_DIR:-/tmp/galapix-build}"
              # PNGs are generated into the build tree (not source data/).
              export GALAPIX_DATADIR="''${GALAPIX_DATADIR:-$GALAPIX_BUILD_DIR/share/galapix}"
              echo "galapix dev shell (CMAKE_BUILD_TYPE=''${CMAKE_BUILD_TYPE:-Debug})"
              echo "  build dir: $GALAPIX_BUILD_DIR"
              echo "  GALAPIX_DATADIR=$GALAPIX_DATADIR"
              echo "  galapix-configure     # cmake -S . -B \$GALAPIX_BUILD_DIR -G Ninja (+ thumtoo, WARNINGS=ON WERROR=ON)"
echo "  version: cmake reads VERSION + .git (0.3.0-dev.N+gHASH)"
              echo "  galapix-build         # incremental cmake --build"
              echo "  galapix-run [args]    # build + run galapix"
              echo "  THUMTOO_SOURCE_DIR    # override thumtoo source (default: external/thumtoo)"
              echo "  galapix-run-gdb [args]# build + gdb --args galapix"
              echo "  nix build             # packaged RelWithDebInfo-style derivation"
              echo "  also: nix develop -c galapix-run /tmp/*.jpg"
            '';
          };
      }
    );
}
