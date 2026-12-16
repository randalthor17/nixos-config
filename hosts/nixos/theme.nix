{ pkgs, ... }:

{
  # The one place to change fonts / icons / cursor / Qt style.
  # Options: modules/nixos/theme.nix. Colors come from Dux Shell.
  theme = {
    fonts = {
      sans = {
        name = "Google Sans Flex";
        package = pkgs.callPackage ../../pkgs/google-sans-flex.nix { };
      };
      mono = {
        name = "GoogleSansCode Nerd Font";
        package = pkgs.nerd-fonts.googlesanscode;
      };
      # 11pt = 14.7px, the closest whole point size (qtengine takes no fractions) to
      # Dux Shell's own 14px text; 12pt (16px) made GTK/Qt apps look oversized.
      size = 11;
    };

    icons = {
      name = "Papirus-Dark";
      package = pkgs.papirus-icon-theme;
      dirs = [
        "Papirus" # Papirus-Dark links into it
        "Papirus-Dark"
      ];
    };

    cursor = {
      name = "Bibata-Modern-Ice";
      package = pkgs.bibata-cursors;
      size = 24;
    };
  };
}
