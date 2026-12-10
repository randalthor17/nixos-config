{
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
}
