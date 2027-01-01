{ pkgs, ... }:

{
  home.sessionVariables = {
    NIXOS_OZONE_WL = "1";
    NIXOS_CONFIG = "/home/rand/nixos-config/flake.nix";
  };

  programs.bash.enable = true;

  home.packages = with pkgs; [
    # NH_FLAKE is set system-wide by programs.nh.flake (modules/nixos/nix.nix)
    (writeShellApplication {
      name = "nfmt";
      runtimeInputs = [
        nixfmt
        treefmt
      ];
      text = ''
        exec treefmt -C "$NH_FLAKE" "$@"
      '';
    })
    (writeShellApplication {
      name = "rebuild";
      runtimeInputs = [
        nixfmt
        treefmt
      ];
      text = ''
        treefmt -C "$NH_FLAKE"
        exec nh os switch "$@"
      '';
    })
    # Pull first: GitHub has the CI bumps and the other machine's commits. --rebase keeps local commits on top,
    # --autostash keeps uncommitted changes. Use gh's token when logged in to avoid GitHub API rate limits.
    (writeShellApplication {
      name = "update";
      runtimeInputs = [
        gh
        git
        nixfmt
        treefmt
      ];
      text = ''
        git -C "$NH_FLAKE" pull --rebase --autostash
        treefmt -C "$NH_FLAKE"
        if token=$(gh auth token --hostname github.com 2>/dev/null) && [ -n "$token" ]; then
          if [ -n "''${NIX_CONFIG:-}" ]; then
            export NIX_CONFIG="$NIX_CONFIG"$'\n'"extra-access-tokens = github.com=$token"
          else
            export NIX_CONFIG="extra-access-tokens = github.com=$token"
          fi
        fi
        exec nh os switch --update "$@"
      '';
    })
    # Bump only the Dux plugins (flake inputs named dux-plugin-*) and switch.
    # The same bump runs daily in .github/workflows/bump-dux-plugins.yml.
    (writeShellApplication {
      name = "update-plugins";
      runtimeInputs = [ jq ];
      text = ''
        cd "$NH_FLAKE"
        mapfile -t inputs < <(jq -r '.nodes.root.inputs | keys[] | select(startswith("dux-plugin-"))' flake.lock)
        nix flake update "''${inputs[@]}"
        nh os switch
      '';
    })
    wl-clipboard
    ripgrep
    fd
    btop
    fastfetch
    ouch # archives: ouch compress / decompress
    unzip
    zip
    tree
  ];
}
