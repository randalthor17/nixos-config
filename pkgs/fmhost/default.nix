{
  lib,
  stdenv,
  pkg-config,
  pipewire,
  speexdsp,
}:

# fmhost/fmpw: runs Fortemedia's FMAPO64.dll (the Windows mic APO of the ThinkPad X1 Carbon 7th) on Linux
# without Wine: a small PE loader with Windows-ABI stubs for the DLL's 182 imports, fake COM objects for the
# audio engine, and an in-memory file system. fmpw wraps it in a PipeWire client, with a linear speexdsp echo
# canceller in front of it.
# The DLL and Lenovo's data files are NOT part of this package: fmpw reads them at run time from
# $FMHOST_ROOT (windows/system32/fmapo64.dll, windows/system32/drivers/*.dat), copied from the Windows install.
stdenv.mkDerivation {
  pname = "fmhost";
  version = "0.1";
  src = ./.;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    pipewire
    speexdsp
  ];
  # Windows-ABI code paths: keep the frame layout plain
  hardeningDisable = [ "fortify" ];
  buildPhase = ''
    flags="-O2 -g -Wall -Wno-unused-parameter -Wno-misleading-indentation -Wno-unused-function -Wno-unused-result \
      -Wno-address-of-packed-member -Wno-unused-variable -Wno-unused-but-set-variable"
    $CC $flags -o fmhost fmhost.c -lpthread
    $CC $flags -o fmpw fmpw.c $(pkg-config --cflags --libs libpipewire-0.3 speexdsp) -lpthread
  '';
  installPhase = ''
    install -Dm755 fmhost $out/bin/fmhost
    install -Dm755 fmpw $out/bin/fmpw
  '';
  meta.platforms = [ "x86_64-linux" ];
}
