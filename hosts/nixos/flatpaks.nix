{ lib, pkgs, ... }:

# Desktop's flatpak apps. The flatpak service and its remotes are shared (modules/nixos/services.nix).
{
  services.flatpak = {
    packages = [
      "org.qbittorrent.qBittorrent"

      # VESTA crystal viewer, from the flats remote (github.com/randalthor17/flats builds and publishes it in CI; a .flatpak
      # bundle can't be used: bundles drop the extra-data info). The package only holds a wrapper; VESTA itself is downloaded
      # from jp-minerals.org on install (hash-pinned in the manifest) and must not be committed anywhere public.
      {
        appId = "org.jp_minerals.VESTA";
        origin = "flats";
      }
    ]
    # Apps only shipped as .flatpak files on GitHub releases (ATK Control,
    # ArtCraft), pinned in pkgs/flatpak-bundles.json. A GitHub Actions job
    # (.github/workflows/bump-flatpaks.yml) bumps them daily, or run
    # pkgs/bump-flatpak-bundles.sh. A new sha256 makes nix-flatpak reinstall the
    # app on rebuild (data in ~/.var/app is kept). To add one: an entry with
    # repo + asset suffix, then run the script. "install": false keeps an entry
    # tracked and bumped without installing it.
    # ATK Control's hidraw access: udev rules in hosts/nixos/default.nix.
    ++ lib.mapAttrsToList (appId: b: {
      inherit appId;
      inherit (b) sha256;
      bundle = "${pkgs.fetchurl { inherit (b) url sha256; }}";
    }) (lib.filterAttrs (_: b: b.install or true) (lib.importJSON ../../pkgs/flatpak-bundles.json));
  };
}
