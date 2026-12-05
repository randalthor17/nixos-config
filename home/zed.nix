{ osConfig, ... }:

# Zed, prebuilt from nixpkgs (the zed-industries flake isn't in its binary cache,
# so it would compile from source on every update).
# Settings below are merged into ~/.config/zed/settings.json, which Zed can
# still edit. Extensions are installed by Zed itself on first launch.
# Language servers Zed downloads on its own run through nix-ld.
let
  t = osConfig.theme;
in
{
  programs.zed-editor = {
    enable = true;

    # Built in: Rust, Go, C/C++, Python, JS/TS, JSON, YAML, Markdown, Bash, CSS.
    extensions = [
      "nix"
      "toml"
      "kdl" # niri config
      "lua"
      "html"
      "make"
      "git-firefly" # .gitignore, commit messages, git config
      "material-icon-theme"
    ];

    userSettings = {
      # Dux renders these from the wallpaper (Theme & Apps -> Zed template),
      # into ~/.config/zed/themes/dank-zed-theme.json.
      theme = {
        mode = "system";
        light = "DankShell Light";
        dark = "DankShell Dark";
      };
      icon_theme = "Material Icon Theme";
      ui_font_family = t.fonts.sans.name;
      buffer_font_family = t.fonts.mono.name;

      telemetry = {
        diagnostics = false;
        metrics = false;
      };
      auto_update = false; # Nix-managed

      # nil + nixfmt from home/dev.nix, not the nixd the extension prefers.
      languages.Nix.language_servers = [
        "nil"
        "!nixd"
      ];
      lsp.nil.settings.formatting.command = [ "nixfmt" ];
    };
  };
}
