{ inputs, ... }:

let
  modules = "${inputs.nixpkgs-dux}/nixos/modules";
  duxModules = [
    "programs/dux-calendar.nix"
    "programs/dux-files.nix"
    "programs/wayland/dux-shell.nix"
    "services/display-managers/dux-greeter.nix"
  ];
in
{
  # Dux 2.2 (dux-qt-runtime instead of Quickshell, with QML caching) is on nixos-unstable-small but
  # not yet on nixos-unstable: take the Dux packages and modules from there. Qt is 6.12.1 on both.
  # Remove this file, the nixpkgs-dux input and the import in default.nix once nixos-unstable has 2.2.
  disabledModules = duxModules;
  imports = map (m: "${modules}/${m}") duxModules;

  nixpkgs.overlays = [
    (
      final: prev:
      let
        dux = inputs.nixpkgs-dux.legacyPackages.${prev.stdenv.hostPlatform.system};
      in
      {
        inherit (dux)
          dux-calendar
          dux-files
          dux-gop
          dux-greeter
          dux-qt-runtime
          dux-search
          dux-shell
          ;
      }
    )
  ];
}
