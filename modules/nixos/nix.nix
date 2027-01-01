{ ... }:

{
  nix.settings = {
    experimental-features = [
      "nix-command"
      "flakes"
    ];
    auto-optimise-store = true;
    # Cachix cache built by .github/workflows/cachix.yml (x1's evdi + kernel
    # modules + initrd), so rebuilds download them instead of compiling.
    extra-substituters = [ "https://randalthor17.cachix.org" ];
    extra-trusted-public-keys = [
      "randalthor17.cachix.org-1:hQAgsjB0Hra+KJqYwCaxtgdOW4WGEY42lmVe66rjnCw="
    ];
  };

  # Flakes only: keep <nixpkgs> pinned to the flake registry, without the
  # default /nix/var/nix/profiles/per-user/root/channels entry (that profile
  # does not exist without channels, so Nix warns about it on every lookup).
  nix.nixPath = [ "nixpkgs=flake:nixpkgs" ];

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
