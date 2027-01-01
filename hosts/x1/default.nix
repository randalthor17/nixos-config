{
  config,
  inputs,
  lib,
  pkgs,
  ...
}:

# ThinkPad X1 Carbon 7th Gen (20QES4MT00): i5-8265U, UHD 620, 16 GB, 14" 1920x1080.
# Disk: 4 GiB ESP + 128 GiB ext4 root on the NVMe; the rest of the drive is left unpartitioned.
# Shares modules/nixos and home/ with the desktop, minus waydroid, libvirt and the declared flatpaks.
{
  imports = [
    ./hardware-configuration.nix
    # throttled (fixes the Whiskey Lake power-limit throttling), intel CPU, SSD trim, trackpoint, laptop defaults
    inputs.nixos-hardware.nixosModules.lenovo-thinkpad-x1-7th-gen
    ../../modules/nixos
    ../../modules/nixos/pdisp.nix # Android as a second monitor; pdispd not started at login
    ../nixos/theme.nix # same fonts, icons, cursor, Qt style as the desktop
    ./dolby-speakers.nix # Windows Dolby speaker tuning as a PipeWire filter chain
    ./mic.nix # internal mic: Fortemedia's Windows processing via fmhost, with echo cancellation
  ];

  networking.hostName = "x1"; # must match the flake attribute
  time.timeZone = "Asia/Dhaka";
  i18n.defaultLocale = "en_US.UTF-8";

  # ---- Firmware / CPU / GPU ----------------------------------------------------
  # Redistributable firmware: Wi-Fi/BT (iwlwifi 9560), SOF DSP firmware and topology for the
  # Cannon Point audio with its digital mic array, i915 GuC/HuC; also enables the intel microcode.
  hardware.enableRedistributableFirmware = true;
  # VA-API video decode/encode on the UHD 620 (iHD driver).
  hardware.graphics.extraPackages = [ pkgs.intel-media-driver ];
  environment.sessionVariables.LIBVA_DRIVER_NAME = "iHD";
  # No thermald: it exits on this model ("dytc_lapmode present: Thermald can't run on this platform"); the
  # firmware's DYTC thermal modes do that job, switched by TLP (tlp-pd) through platform_profile.

  # ---- Power -------------------------------------------------------------------
  # TLP instead of power-profiles-daemon (the desktop's): USB/PCIe/SATA runtime power management, Wi-Fi power
  # saving on battery, separate AC/battery settings and the ThinkPad charge thresholds.
  # tlp-pd serves the power-profiles-daemon D-Bus API, so Dux's power profile switcher keeps working.
  services.tlp = {
    enable = true;
    pd.enable = true;
    settings = {
      # Battery wear: start charging below 75 %, stop at 80 %. Full charge once: `sudo tlp fullcharge`.
      START_CHARGE_THRESH_BAT0 = 75;
      STOP_CHARGE_THRESH_BAT0 = 80;
      # On AC (TLP's "performance" profile, picked automatically when plugged in): full speed for responsiveness.
      # Battery keeps TLP's defaults ("balanced").
      CPU_SCALING_GOVERNOR_ON_AC = "performance";
      CPU_ENERGY_PERF_POLICY_ON_AC = "performance";
      CPU_BOOST_ON_AC = 1;
      PLATFORM_PROFILE_ON_AC = "performance";
      PCIE_ASPM_ON_AC = "performance";
      RUNTIME_PM_ON_AC = "on";
      WIFI_PWR_ON_AC = "off";

      # Battery idle draw. TLP's default ASPM policy on battery is the firmware's ("default"), which leaves the
      # PCIe L1 substates off; without L1.2 on the NVMe and Wi-Fi links the package rarely gets past PC3, while
      # with it it can reach PC8-PC10 at idle. Check with `sudo powertop` (Idle stats, "Pkg(HW)" column).
      PCIE_ASPM_ON_BAT = "powersupersave";
      PCIE_ASPM_ON_SAV = "powersupersave";
      # No HWP dynamic boost on battery: brief wakeups (timers, notifications) don't jump to turbo clocks.
      # Turbo itself stays on in "balanced"; "power-saver" turns it off (TLP's default for that profile).
      CPU_HWP_DYN_BOOST_ON_BAT = 0;
    };
  };
  # CPU scheduler: scx_lavd instead of the desktop's scx_bpfland (modules/nixos/performance.nix). lavd's core
  # compaction keeps light loads on as few cores as it can, so the rest stay in deep C-states; bpfland's battery
  # mode only prefers slower cores, which this CPU (4 identical cores) doesn't have. --autopower picks lavd's
  # power mode from the system's active power profile (set by TLP), so AC stays fast. Same pinned slice as
  # scx_loader's own lavd defaults.
  services.scx-loader.config = {
    default_sched = lib.mkForce "scx_lavd";
    default_mode = "Auto";
    scheds.scx_lavd.auto_mode = [
      "--autopower"
      "--pinned-slice-us"
      "500"
    ];
  };
  # Bluetooth stays off at boot; turn it on from the shell when needed.
  hardware.bluetooth.powerOnBoot = false;
  # For measuring: `sudo powertop` (package C-states, wakeups per process, device runtime PM).
  # Not powertop's auto-tune service: it fights TLP and autosuspends USB input devices.
  environment.systemPackages = [ pkgs.powertop ];

  # ---- Laptop peripherals ------------------------------------------------------
  services.fprintd.enable = true; # Synaptics 06cb:00bd; enroll with `fprintd-enroll`

  # Face unlock: Howdy on the IR camera (/dev/video2, 640x360 greyscale). Enroll with `sudo howdy add`.
  # Howdy can be fooled (see the services.howdy docs): it is a convenience, the password still works everywhere.
  # Login through the greeter with face/fingerprint leaves gnome-keyring locked (it needs the password).
  services.howdy = {
    enable = true;
    control = "sufficient";
  };
  # polkit's auth helper runs sandboxed (DevicePolicy=closed, only USB devices allowed for fprintd), so Howdy
  # can't open the IR camera there and polkit auth fails. Allow video4linux devices too.
  systemd.services."polkit-agent-helper@".serviceConfig.DeviceAllow = [ "char-video4linux rw" ];
  # IR LEDs: off by default on many ThinkPads. One-time, with the lid open: `sudo linux-enable-ir-emitter configure`.
  services.linux-enable-ir-emitter.enable = true;
  # Face first (4 s timeout), then fingerprint (waits for a touch), then password. Howdy defaults to after fprintd.
  security.pam.services =
    lib.genAttrs
      [
        "sudo"
        "polkit-1"
        "login"
        "su"
        "systemd-run0"
        "dms-greeter"
      ]
      (_: {
        rules.auth.howdy.order = 11350;
      });
  services.hardware.bolt.enable = true; # Thunderbolt 3 device authorization (boltctl)
  services.fwupd.enable = true; # BIOS, EC, Thunderbolt and fingerprint firmware from LVFS

  # ---- Swap / hibernation ------------------------------------------------------
  # zram (modules/nixos/performance.nix) is used first; the 16 GiB swapfile has lower priority and
  # holds the image on hibernate. resume_offset: first physical block of the file
  # (`filefrag -v /var/lib/swapfile`, first extent). Recreating the file changes it.
  swapDevices = [
    {
      device = "/var/lib/swapfile";
      size = 16 * 1024;
    }
  ];
  boot.resumeDevice = "/dev/disk/by-uuid/23420649-2946-4f21-bb3c-111d23d1aee7";
  boot.kernelParams = [
    "resume_offset=34816"
    # Kernel soft/hard-lockup watchdog off: its per-CPU timer wakes every core every few seconds.
    # (TLP already turns the NMI watchdog off; this also stops the softlockup hrtimer.)
    "nowatchdog"
  ];

  # Lid closed: suspend, and hibernate after 10 minutes asleep so the battery is not drained.
  services.logind.settings.Login = {
    HandleLidSwitch = "suspend-then-hibernate";
    HandleLidSwitchExternalPower = "suspend";
  };
  systemd.sleep.settings.Sleep.HibernateDelaySec = "10min";

  # ---- Boot speed ----------------------------------------------------------------
  # Menu (older generations) shows for 1 s; press a key to stop the countdown.
  boot.loader.timeout = lib.mkForce 1;
  # systemd-boot reads the kernel and initrd through the firmware's slow FAT driver, so
  # initrd size is loader time. The stock microcode image carries every Intel CPU (16 MB,
  # uncompressed); keep only this i5-8265U's: family 6, model 142, stepping 12 = 0x806ec.
  hardware.cpu.intel.microcodePackage = pkgs.microcode-intel.overrideAttrs (old: {
    installPhase = lib.replaceStrings [ " -w kernel/" ] [ " -s 0x806ec -w kernel/" ] old.installPhase;
  });
  # Root is a plain ext4 partition: no LVM, no LUKS, so the initrd needs neither lvm2 nor
  # the TPM2 stack (tpm2-tss, openssl). TPM use after boot (systemd-creds) does not
  # depend on these.
  boot.initrd.services.lvm.enable = false;
  boot.initrd.systemd.tpm2.enable = false;
  # Smaller initrd to read; zstd decompresses as fast at -19 as at the default -10.
  boot.initrd.compressorArgs = [
    "-19"
    "-T0"
  ];
  # Home Manager reruns its whole activation on every boot (~1.7 s, and it holds back
  # systemd-user-sessions, so the greeter waits). The links in ~ persist across boots, so
  # skip it when the generation it would activate is already the current one. A switch
  # or a boot into a new generation still activates (the store paths differ).
  systemd.services."home-manager-rand".serviceConfig.ExecCondition =
    let
      hm = config.home-manager.users."rand";
    in
    "${pkgs.bash}/bin/bash -c '[ \"$(${pkgs.coreutils}/bin/readlink ${hm.home.homeDirectory}/.local/state/home-manager/gcroots/current-home)\" != ${hm.home.activationPackage} ]'";

  # Keep the original value from the install; don't bump it.
  system.stateVersion = "27.05";
}
