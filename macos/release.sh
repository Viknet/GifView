#!/bin/sh
# Builds, checks, signs and notarizes build/GifView-VERSION.zip for
# distribution. Windows appear on screen for about 30 s during the checks.
#
# Needs a "Developer ID Application" certificate and a notarytool login saved
# with: xcrun notarytool store-credentials gifview
set -eu
cd "$(dirname "$0")/.."
macos/bundle.sh
tests/ui/run.py
app=build/GifView.app
version=$(plutil -extract CFBundleShortVersionString raw macos/Info.plist)
zip=build/GifView-$version.zip

codesign --force --options runtime --timestamp --sign "Developer ID Application" "$app"
codesign --verify --strict "$app"

rm -f "$zip"
ditto -c -k --keepParent "$app" "$zip"
xcrun notarytool submit "$zip" --keychain-profile "${NOTARY_PROFILE:-gifview}" --wait
# Fails if the app was rejected. The ticket goes into the app, so zip it again.
xcrun stapler staple "$app"
rm "$zip"
ditto -c -k --keepParent "$app" "$zip"

spctl --assess --type execute --verbose "$app"
echo "$zip"
