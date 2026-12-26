{ config, ... }:

{
  boot = {
    loader.systemd-boot = {
      enable = true;
      # Highest mode the firmware offers: the monitor's native 1920x1080.
      consoleMode = "max";
    };
    loader.efi.canTouchEfiVariables = true;
    # Menu (older generations) shows for 2 s; press a key to stop the countdown.
    loader.timeout = 2;

    kernelParams = [
      "quiet"
      "splash"
      "console=/dev/null"
    ];
    kernelModules = [ "i2c-dev" ];
  };

  # Text consoles (tty2+, Ctrl+Alt+F2..) through kmscon instead of the kernel VT:
  # proper Unicode and TrueType fonts (the theme's monospace font), same keyboard
  # layout as the desktop. tty1 stays the greeter's (greetd).
  # Disabled: kmscon holds DRM master on its VT and runs the shell in a pty, so a
  # compositor can't be started from it (no `niri-session` from a TTY as a
  # fallback if the greeter breaks). The kernel VT + getty is used instead.
  services.kmscon = {
    enable = false;
    useXkbConfig = true;
    config = {
      # Software rendering. The GPU text renderer (gltex) packs glyphs edge to
      # edge in one texture (no padding) and samples it with GL_LINEAR
      # (gl_tex_new() in src/shl/gl_shader.c), so glyph edges pick up thin lines
      # from their neighbours. Patching it to GL_NEAREST removed the lines but
      # left other glyphs glitchy. A console doesn't need the GPU.
      hwaccel = false;
      font-name = config.theme.fonts.mono.name;
      # pango: renders through fontconfig/cairo (anti-aliased, like other apps)
      # and sizes the cell from the font's real line height. The default
      # freetype engine squeezed glyphs into a font-size-tall cell (clipped,
      # jagged). Size = glyph height in px: 15 matches kitty's 11pt (~14.7px).
      font-engine = "pango";
      font-size = 15;
    };
  };
}
