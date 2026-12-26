{ ... }:

{
  nix.settings = {
    experimental-features = [
      "nix-command"
      "flakes"
    ];
    auto-optimise-store = true;
  };

  # nh: nicer rebuilds (`nh os switch`); knows the flake path, so no --flake needed.
  # GC stays with nix.gc below (programs.nh.clean would conflict with it).
  programs.nh = {
    enable = true;
    flake = "/home/rand/nixos-config";
  };

  # Man pages only: no /share/doc or info outputs in the system profile. Each one
  # is another package output to fetch, or build when the cache lacks it (e.g.
  # python3's Sphinx docs). The NixOS manual stays: it provides configuration.nix(5).
  documentation.doc.enable = false;
  documentation.info.enable = false;

  nix.gc = {
    automatic = true;
    dates = "weekly";
    options = "--delete-older-than 3d";
  };

  nixpkgs.config = {
    allowUnfree = true;
    problems.handlers = {
      "gtk+".broken = "warn"; # or "ignore"
    };
  };
}
