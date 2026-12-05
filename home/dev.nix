{ config, pkgs, ... }:

{
  programs.git = {
    enable = true;
    settings = {
      user = {
        name = "randalthor17";
        email = "itsmehauhon@gmail.com";
      };
    };
  };

  # Syntax-highlighted diffs for git diff/show/log -p (n/N jump between files).
  programs.delta = {
    enable = true;
    enableGitIntegration = true;
    options.navigate = true;
  };

  # GitHub CLI: PRs, issues, Actions runs (`gh run list/watch`). Log in once: `gh auth login`.
  programs.gh = {
    enable = true;
    settings = {
      git_protocol = "ssh"; # this repo's remote is SSH
      aliases.co = "pr checkout";
    };
  };

  # Claude Code (pkgs.claude-code). No settings here, so ~/.claude/settings.json
  # stays Claude Code's own (it edits it itself: permissions, plugins, ...).
  programs.claude-code.enable = true;

  # Per-project toolchains: a flake devShell + `.envrc` with `use flake`, loaded
  # on cd. nix-direnv caches the shell and keeps it from being GC'd.
  # New C/C++ project: `nix flake init -t ~/nixos-config#c && direnv allow`.
  programs.direnv = {
    enable = true;
    nix-direnv.enable = true;
    config.global.hide_env_diff = true;
  };

  home.packages = with pkgs; [
    # Nix (for editing this config)
    treefmt
    nixfmt
    statix
    nil

    # Tools installed outside Nix (language servers etc.), into ~/.local/bin;
    # their native binaries run through nix-ld (modules/nixos/nix-ld.nix).
    #   Python: uv tool install python-lsp-server   (one isolated env per tool)
    #   npm:    npm install -g pyright               (prefix below)
    uv
    nodejs

    # Data / scripts
    jq
    yq-go # yq: jq for YAML/TOML (workflows, configs)
    shellcheck
    shfmt

    # Inspecting binaries and hardware
    file
    pciutils # lspci
    usbutils # lsusb

    # C/C++ toolchains (gcc, gdb, make, cmake, pkg-config, clang-tools) live in
    # project dev shells now: there pkg-config finds the shell's libraries.
  ];

  # `npm install -g` into ~/.local (nodejs' own prefix is the read-only store).
  # An env var, not ~/.npmrc: npm writes that file itself (npm login, config set).
  home.sessionVariables.NPM_CONFIG_PREFIX = "${config.home.homeDirectory}/.local";
  home.sessionPath = [ "${config.home.homeDirectory}/.local/bin" ];
}
