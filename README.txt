RGBMix for iPhone (iOS 15 or newer)

Build without a Mac
  Put this folder into a GitHub repository. GitHub builds the app by itself (see .github/workflows/ios.yml).
  Open the repository, Actions, the newest run, and download RGBMix-iPhone at the bottom. Inside is RGBMix.ipa.
  It is not signed. Sideloadly or AltStore sign it with your Apple ID and install it by cable from Windows.
  With a free Apple ID the app works for 7 days and then has to be installed again.

Build with a Mac
  Open RGBMix.xcodeproj, choose your team under Signing, connect the iPhone and press Run.

Folders
  RGBMix/App.mm      iPhone side: photo library, permissions, saving, replacing, sharing
  RGBMix/core.cpp    everything the app does with photos (same logic as the Android app)
  RGBMix/engine      the RGBMix engine, shared with Android
  RGBMix/ui          the screens, shared with Android
  test               runs the logic and the screens on a Linux computer
  sync.sh            copies engine and screens from the Android project after a change
