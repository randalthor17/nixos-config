{ lib, pkgs, ... }:

# Performance tuning for this desktop (Ryzen 5 7600, 15 GB RAM, SATA SSD root).
# Not for gaming: favours desktop responsiveness under load (builds, VMs).
{
  # ---- Kernel ----------------------------------------------------------------
  # Newest mainline: latest amdgpu/amd-pstate/sched_ext work. Out-of-tree modules
  # (evdi, hid-hwre, hid-valuetop, it87) are rebuilt against it.
  boot.kernelPackages = pkgs.linuxPackages_latest;

  # ---- CPU scheduler -----------------------------------------------------------
  # sched_ext BPF scheduler: bpfland prioritises interactive tasks (the ones that
  # sleep and wake often: compositor, shell, editor) over CPU hogs like builds.
  # Falls back to the kernel's EEVDF if it ever exits. scx_loader runs it and can
  # switch schedulers at run time (scxctl). Off: services.scx-loader.enable = false.
  services.scx-loader = {
    enable = true;
    config.default_sched = "scx_bpfland";
  };

  # ---- Memory ----------------------------------------------------------------
  # zram is far faster than the SATA swap partition (which stays as overflow at
  # lower priority), so swap to it early and in single pages:
  # - swappiness 180: prefer compressing cold anon pages over dropping file cache
  # - page-cluster 0: no readahead on swap-in (pointless for compressed RAM)
  # - watermarks: wake kswapd earlier, no boosting after fragmentation events
  zramSwap = {
    enable = true;
    memoryPercent = 100; # max uncompressed size; zstd fits ~3x into actual RAM
  };
  boot.kernel.sysctl = {
    "vm.swappiness" = 180;
    "vm.page-cluster" = 0;
    "vm.watermark_boost_factor" = 0;
    "vm.watermark_scale_factor" = 125;
  };

  # Kill the offending user app (by memory pressure) before the whole desktop
  # stalls, instead of the kernel OOM killer picking something late.
  systemd.oomd.enableUserSlices = true;

  # ---- Nix -----------------------------------------------------------------
  nix = {
    settings = {
      # Dedup the store on a weekly timer (below) instead of on every write,
      # which slows each build.
      auto-optimise-store = lib.mkForce false;
      # 15 GB RAM: at most 3 builds x 4 threads, so big Rust/C++ builds don't
      # push the desktop into swap. Downloads are unaffected.
      max-jobs = 3;
      cores = 4;
    };
    optimise.automatic = true;
    # Builds yield to everything else for CPU and disk.
    daemonCPUSchedPolicy = "idle";
    daemonIOSchedClass = "idle";
  };

  # ---- Boot / services -------------------------------------------------------
  # Don't block boot on libvirt-guests restoring VMs; libvirtd still starts.
  virtualisation.libvirtd.onBoot = "ignore";

  # No access-time writes on every file read (the store is read constantly).
  fileSystems."/".options = [ "noatime" ];
}
