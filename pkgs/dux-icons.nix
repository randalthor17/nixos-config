# Dux Icons: the generator behind Dux Shell's generated icon theme (Settings ->
# Appearance -> Icons). Dux runs the `dux-icons` command when it is on PATH and
# writes the theme to ~/.local/share/icons/dux-icons. Not in nixpkgs yet.
# MIT, https://github.com/duxlabs-dev/dux-icons
{
  lib,
  buildGoModule,
  fetchFromGitHub,
}:

buildGoModule rec {
  pname = "dux-icons";
  version = "2.2.0";

  src = fetchFromGitHub {
    owner = "duxlabs-dev";
    repo = "dux-icons";
    rev = "v${version}";
    hash = "sha256-zWdjF1x7T/Oz4GzOBOyqBpu+q7NYyIWInw1fzPGAZac=";
  };

  # No Go dependencies; the SVG sources are embedded in the binary.
  vendorHash = null;
  subPackages = [ "cmd/dux-icons" ];

  meta = {
    description = "Icon theme generated from your Material colors, for Dux Shell";
    homepage = "https://github.com/duxlabs-dev/dux-icons";
    license = lib.licenses.mit;
    mainProgram = "dux-icons";
    platforms = lib.platforms.linux;
  };
}
