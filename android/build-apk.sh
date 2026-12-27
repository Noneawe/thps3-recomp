#!/usr/bin/env bash
# Build the Android app (arm64-v8a, Vulkan 1.1 on): android/out/thps3-<n>.apk
# The first build takes about 20 minutes, later ones about a minute or two.
set -euo pipefail
cd "$(dirname "$0")/.."
SDK=${ANDROID_HOME:-$HOME/Android/sdk}; NDK=${ANDROID_NDK_HOME:-$(ls -d "$SDK"/ndk/* | sort -V | tail -1)}
export JAVA_HOME=${JAVA_HOME:-$HOME/Android/jdk-17.0.21.1+2}
export PATH=$(ls -d "$SDK"/cmake/*/bin | sort -V | tail -1):$JAVA_HOME/bin:$PATH
D=${BO3_ANDROID_DEPS:-$HOME/.cache/bo3-android-deps}     # SDL2 and glslang, from Takedawn's fetch-deps.sh
API=33; LLVM=$NDK/toolchains/llvm/prebuilt/linux-x86_64; LIBS=$LLVM/sysroot/usr/lib/aarch64-linux-android
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1); JAR=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)/android.jar
B=build/android; O=$B/apk; mkdir -p android/out
N=$(( $(cat android/build-number 2>/dev/null || echo 0) + 1 ))

cmake -S . -B $B -G Ninja -DCMAKE_BUILD_TYPE=Release -DTHPS3_PGO=${THPS3_PGO:-use} -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_shared \
  -DCMAKE_FIND_ROOT_PATH="$D/SDL2;$D/glslang" -DCMAKE_PREFIX_PATH="$D/SDL2;$D/glslang" -DTHPS3_SDL2="$D/SDL2" \
  -DVulkan_INCLUDE_DIR="$LLVM/sysroot/usr/include" -DVulkan_LIBRARY="$LIBS/$API/libvulkan.so" > $B.log 2>&1 || { tail -20 $B.log; exit 1; }
ninja -C $B -j"${JOBS:-3}" thps3 | tail -n 15

rm -rf $O; mkdir -p $O/{gen,classes,dex,values,pack/lib/arm64-v8a}
printf '<resources><string name="app_name">THPS3 #%s</string><string name="no_files">%s</string></resources>\n' "$N" \
  'Brak plików gry. Skopiuj folder game_files z komputera do:\n%1$s' > android/res/values/strings.xml
"$BT/aapt2" compile --dir android/res -o $O/res.zip
"$BT/aapt2" link -o $O/app.apk -I "$JAR" --manifest android/AndroidManifest.xml --java $O/gen \
  --version-code "$N" --version-name "0.$N" --min-sdk-version $API --target-sdk-version 34 $O/res.zip
javac -nowarn -Xlint:none -source 17 -target 17 -encoding UTF-8 -classpath "$JAR" -d $O/classes \
  $(find "$D/SDL2/java" android/java $O/gen -name '*.java')
"$BT/d8" --release --min-api $API --lib "$JAR" --output $O/dex $(find $O/classes -name '*.class')
cp $B/libmain.so "$D/SDL2/lib/libSDL2.so" "$LIBS/libc++_shared.so" $O/pack/lib/arm64-v8a/
"$LLVM/bin/llvm-strip" --strip-unneeded $O/pack/lib/arm64-v8a/*.so
cp $O/dex/classes.dex $O/pack/; (cd $O/pack && zip -qr ../app.apk classes.dex lib)
"$BT/zipalign" -f 4 $O/app.apk $O/aligned.apk
KS=$HOME/.android/bo3-debug.keystore                    # one key for every build, or Android refuses the update
APK=android/out/thps3-$N.apk
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android --out $APK $O/aligned.apk
rm -f $APK.idsig; echo $N > android/build-number; ls -l $APK
