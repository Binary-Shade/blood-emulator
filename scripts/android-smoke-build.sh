#!/bin/sh
# Build guest/android/smoke into out/smoke/smoke.apk with a throwaway test key.
set -e
cd "$(dirname "$0")/.."
T=.tools/android-build; BT=$(ls -d $T/bt/*/); JAR=$(ls $T/plat/*/android.jar); S=guest/android/smoke; O=out/smoke
mkdir -p $O/classes
"${BT}aapt2.exe" link -o $O/base.apk --manifest $S/AndroidManifest.xml -I "$JAR"
javac -nowarn -source 17 -target 17 -cp "$JAR" -d $O/classes $S/src/emulator/smoke/*.java 2>&1 | grep -v warning || true
java -cp "${BT}lib/d8.jar" com.android.tools.r8.D8 --release --min-api 29 --lib "$JAR" --output $O $O/classes/emulator/smoke/*.class
python -I -c "import sys,zipfile;z=zipfile.ZipFile(sys.argv[1],'a');z.write(sys.argv[2],'classes.dex');z.close()" $O/base.apk $O/classes.dex
"${BT}zipalign.exe" -f 4 $O/base.apk $O/aligned.apk
[ -f $O/test.p12 ] || keytool -genkeypair -keystore $O/test.p12 -storetype PKCS12 -storepass android -alias test -keyalg RSA -keysize 2048 -validity 10000 -dname CN=smoke-test 2>/dev/null
java -jar "${BT}lib/apksigner.jar" sign --ks $O/test.p12 --ks-pass pass:android --out $O/smoke.apk $O/aligned.apk
java -jar "${BT}lib/apksigner.jar" verify --verbose $O/smoke.apk | head -4
"${BT}aapt2.exe" dump badging $O/smoke.apk | head -3
