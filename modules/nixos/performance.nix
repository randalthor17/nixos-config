{ lib, pkgs, ... }:

# Performance tuning for the desktop (Ryzen 5 7600, 15 GB RAM, SATA SSD root),
# shared with the laptop (hosts/x1 overrides the scheduler and uses a swapfile).
# Not for gaming: favours desktop responsiveness under load (builds, VMs).
{
  # ---- Kernel ----------------------------------------------------------------
  # Newest mainline: latest amdgpu/amd-pstate/sched_ext work. Out-of-tree modules
  # (evdi, hid-hwre, hid-valuetop) are rebuilt against it.
  boot.kernelPackages = pkgs.linuxPackages_latest.extend (
    _: prev: {
      # evdi 1.15.1 doesn't build on 7.4 (drm_fb_helper.h is gone); upstream
      # master has the fix but no release yet. Drop once nixpkgs ships > 1.15.1.
      evdi = prev.evdi.overrideAttrs {
        version = "1.15.1-unstable-2026-12-04";
        patches = [ ]; # nixpkgs' conftest fix is upstream now
        src = pkgs.fetchFromGitHub {
          owner = "DisplayLink";
          repo = "evdi";
          rev = "bd30781170116687cc6bc8615231dc8a9ab74205";
          hash = "sha256-f0RYmDbF5wdCEcfaNuv+7SdrDmbFluSTRSM9hIRo1Lk=";
        };
      };
    }
  );

  # ---- CPU scheduler -----------------------------------------------------------
  # sched_ext BPF scheduler: bpfland prioritises interactive tasks (the ones that
  # sleep and wake often: compositor, shell, editor) over CPU hogs like builds.
  # Falls back to the kernel's EEVDF if it ever exits. scx_loader runs it and can
  # switch schedulers at run time (scxctl). Off: services.scx-loader.enable = false.
  services.scx-loader = {
    enable = true;
    config.default_sched = "scx_bpfland";
  };

  # Rule-based nice/ionice (root, so it can raise priority): compositor, shell
  # and audio above normal apps, background tools below. Complements bpfland.
  services.ananicy = {
    enable = true;
    package = pkgs.ananicy-cpp;
    rulesProvider = pkgs.ananicy-rules-cachyos;
  };

  # ---- Memory ----------------------------------------------------------------
  # zram is far faster than the SATA swap partition (which stays as overflow at
  # lower priority), so swap to it early and in single pages:
  # - swappiness 180: prefer compressing cold anon pages over dropping file cache
  # - page-cluster 0: no readahead on swap-in (pointless for compressed RAM)
  # - watermarks: wake kswapd earlier, no boosting after fragmentation events
  # - dirty limits: start writeback early and cap dirty data, so big writes
  #   (downloads, USB copies) flush in short bursts instead of stalling the desktop
  zramSwap = {
    enable = true;
    memoryPercent = 100; # max uncompressed size; zstd fits ~3x into actual RAM
  };
  boot.kernel.sysctl = {
    "vm.swappiness" = 180;
    "vm.page-cluster" = 0;
    "vm.watermark_boost_factor" = 0;
    "vm.watermark_scale_factor" = 125;
    "vm.dirty_background_bytes" = 67108864; # 64 MiB
    "vm.dirty_bytes" = 268435456; # 256 MiB
  };

  # Kill the offending user app (by memory pressure) before the whole desktop
  # stalls, instead of the kernel OOM killer picking something late.
  systemd.oomd.enableUserSlices = true;

  # ---- Nix -----------------------------------------------------------------
  nix = {
    settings = {
      # Dedup the store on a daily timer (below) instead of on every write,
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
  # Idle policy alone doesn't bound cgroup CPU share; a low weight does.
  systemd.services.nix-daemon.serviceConfig.CPUWeight = 10;

  # The daily store dedup yields to everything, like the daemon above.
  systemd.services.nix-optimise.serviceConfig = {
    CPUSchedulingPolicy = "idle";
    IOSchedulingClass = "idle";
  };

  # BFQ on SATA/USB disks: keeps the desktop's small reads responsive while a
  # build or the store optimise saturates the disk. NVMe stays on none.
  services.udev.extraRules = ''
    ACTION=="add|change", KERNEL=="sd[a-z]*", ATTR{queue/scheduler}="bfq"
  '';

  # ---- Boot / services -------------------------------------------------------
  # Don't block boot on libvirt-guests restoring VMs; libvirtd still starts.
  virtualisation.libvirtd.onBoot = "ignore";

  # No access-time writes on every file read (the store is read constantly).
  fileSystems."/".options = [ "noatime" ];
}
