{ ... }:

{
  boot = {
    loader.systemd-boot = {
      enable = true;
      # Highest mode the firmware offers: the monitor's native 1920x1080.
      consoleMode = "max";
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
}
