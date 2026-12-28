{
  lib,
  stdenv,
  ladspa-header,
}:

# LADSPA plugin: MVDR beamformer for the ThinkPad X1 Carbon 7th's 4-mic array (see x1_beamformer.c).
# Also installs x1-beamformer-cli, the same code as a stdin/stdout filter for offline tests.
stdenv.mkDerivation {
  pname = "x1-beamformer";
  version = "0.1";
  src = ./x1_beamformer.c;
  dontUnpack = true;
  buildInputs = [ ladspa-header ];
  buildPhase = ''
    $CC -O2 -Wall -Wextra -shared -fPIC -o x1_beamformer.so $src -lm
    $CC -O2 -Wall -Wextra -DX1BF_CLI -o x1-beamformer-cli $src -lm
  '';
  installPhase = ''
    install -Dm755 x1_beamformer.so $out/lib/ladspa/x1_beamformer.so
    install -Dm755 x1-beamformer-cli $out/bin/x1-beamformer-cli
  '';
  meta.platforms = lib.platforms.linux;
}
