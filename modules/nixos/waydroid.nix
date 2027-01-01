{
  config,
  lib,
  pkgs,
  ...
}:

let
  # Everything Waydroid stores (images, overlay, the Android /data) goes to the TEST drive, because / is nearly full.
  # That drive is mounted by udisks after login, so the container is not started at boot:
  #   sudo systemctl start waydroid-container && waydroid session start
  state = "/run/media/rand/TEST/googlebook/waydroid";
in
{
  virtualisation.waydroid.enable = true;
  # The kernel has no legacy iptables tables, so host-side NAT must use nftables.
  virtualisation.waydroid.package = pkgs.waydroid-nftables;

  environment.systemPackages = [ pkgs.wl-clipboard ]; # clipboard sharing

  systemd.tmpfiles.rules = [
    # "L", not "L+": never replace a real directory that already holds data.
    "L /var/lib/waydroid - - - - ${state}/var-lib"
    "L /etc/waydroid-extra - - - - ${state}/extra"
    "L /home/rand/.local/share/waydroid - - - - ${state}/user-data"
  ];

  # Kernel support the Googlebook image needs, as out-of-tree modules for exactly the running kernel (reboot after a kernel update is
  # not special: they are rebuilt with it). Same legacy-iptables and secctx packages as the gbos-waydroid project's `nixosModules.kernel`, plus gbos_vexemu:
  #  - legacy iptables tables: Android's netd uses the legacy API and nixpkgs kernels are built without it
  #  - gbos_secctx_generic: binder security context for keystore2 when no LSM is active (see pkgs/gbos-kernel/)
  boot.extraModulePackages = [
    (pkgs.callPackage ../../pkgs/gbos-kernel/netfilter-legacy.nix {
      kernel = config.boot.kernelPackages.kernel;
    })
    (pkgs.callPackage ../../pkgs/gbos-kernel/secctx.nix { kernel = config.boot.kernelPackages.kernel; })
    # run-time fallback for AVX-VNNI inside signed APK libraries the image patcher cannot touch; ~0.2-0.7 us per trapped instruction
    (pkgs.callPackage ../../pkgs/gbos-kernel/vexemu.nix { kernel = config.boot.kernelPackages.kernel; })
  ];
  boot.kernelModules = [
    "ip_tables"
    "iptable_filter"
    "iptable_nat"
    "iptable_mangle"
    "iptable_raw"
    "ip6_tables"
    "ip6table_filter"
    "ip6table_nat"
    "ip6table_mangle"
    "ip6table_raw"
    "gbos_secctx_generic"
    "gbos_vexemu"
  ];

  # GBOS (the Googlebook image in Waydroid): things its installer would write into /etc, which is read-only here.
  boot.kernel.sysctl."fs.inotify.max_user_watches" = 524288; # system_server shares the user's inotify watches
  # Keep the container's uinput devices away from the host's libinput/logind, and its ~45 loop devices out of the file manager.
  # Same files as recipe/65-... and 66-... of the gbos-waydroid project; the numbers matter (before 70-power-switch.rules).
  services.udev.packages = [
    (pkgs.writeTextDir "etc/udev/rules.d/65-waydroid-input-ignore.rules" (
      builtins.readFile ./waydroid/65-waydroid-input-ignore.rules
    ))
    (pkgs.writeTextDir "etc/udev/rules.d/66-waydroid-loop-ignore.rules" (
      builtins.readFile ./waydroid/66-waydroid-loop-ignore.rules
    ))
  ];

  systemd.services.waydroid-container = {
    wantedBy = lib.mkForce [ ];
    unitConfig.ConditionPathIsDirectory = "${state}/var-lib";
  };
}
