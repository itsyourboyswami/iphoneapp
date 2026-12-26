#!/bin/sh
# Copies the engine and the screens, which Android and iPhone share, into the iPhone project.
cd "$(dirname "$0")"; E=${1:-../src3}; U=${2:-../android/app/assets/ui}; mkdir -p RGBMix/engine RGBMix/ui
cp $E/engine.cpp $E/rgbmix.cpp $E/score.h $E/detect.h $E/meta.h $E/net.h $E/net2.h $E/pool.h $E/prior.h $E/prior4.h $E/v4.h $E/stb_image.h $E/stb_image_write.h RGBMix/engine/; cp -r $E/mozjpeg RGBMix/engine/; cp $U/* RGBMix/ui/
