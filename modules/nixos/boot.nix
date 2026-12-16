{
  config,
  inputs,
  lib,
  pkgs,
  ...
}:

{
  imports = [ inputs.lanzaboote.nixosModules.lanzaboote ];

  boot = {
    # Secure Boot via lanzaboote: it installs a signed systemd-boot and signs
    # each generation's kernel + initrd with the keys in /var/lib/sbctl
    # (created on the first switch). The firmware trusts them because the db
    # certificate (CN=Database Key) was appended to its db in the BIOS, next to
    # Gigabyte's and Microsoft's keys (which the GPU's option ROM and Bazzite's
    # shim need). This board couldn't be put into Setup Mode, so no
    # `sbctl enroll-keys`. To redo it (e.g. after a BIOS reset):
    #   1. sudo openssl x509 -in /var/lib/sbctl/keys/db/db.pem -outform DER -out /boot/nixos-db.der
    #   2. BIOS: Boot -> Secure Boot -> Mode: Custom -> Key Management ->
    #      Authorized Signatures (db) -> Append -> nixos-db.der
    #   3. Secure Boot on; `bootctl status` shows "enabled (user)"
    loader.systemd-boot = {
      enable = lib.mkForce false; # replaced by lanzaboote
      # Highest mode the firmware offers: the monitor's native 1920x1080.
      # (lanzaboote reads this and loader.timeout for its loader.conf.)
      consoleMode = "max";
    };
    lanzaboote = {
      enable = true;
      pkiBundle = "/var/lib/sbctl";
      autoGenerateKeys.enable = true;
      # No kernel command-line editing at the menu (e.g. init=/bin/sh), which
      # would sidestep Secure Boot.
      settings.editor = false;
    };
    loader.efi.canTouchEfiVariables = true;
    # Boot straight into the default entry. Menu (older generations): hold Space while booting.
    loader.timeout = 0;

    kernelParams = [
      "quiet"
      "splash"
      "console=/dev/null"
    ];
    kernelModules = [ "i2c-dev" ];
  };

  environment.systemPackages = [ pkgs.sbctl ];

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
