{
  config,
  pkgs,
  ...
}:

# MATLAB lives in ~/Matlab and runs in a plain podman container (Ubuntu 24.04, see
# ./Containerfile), started by `matlab-box`. No distrobox: nothing inside the container
# comes from the Nix store, so garbage collection and updates can't break it.
# Home is mounted at the same path, so MATLAB's prefs and licence work as before.
# Needs podman (modules/nixos/services.nix). First launch builds the image;
# rebuild it with `matlab-box build`.
let
  matlabDir = "${config.home.homeDirectory}/Matlab";
  image = "localhost/matlab-box";
  matlabBox = pkgs.writeShellScriptBin "matlab-box" ''
    # podman needs the setuid newuidmap from the NixOS wrappers.
    export PATH=/run/wrappers/bin:/run/current-system/sw/bin:$PATH

    build() {
      podman build --pull=newer -t ${image} -f ${./Containerfile} "$(mktemp -d)"
    }

    run_in_box() {
      tty=$1; shift
      podman image exists ${image} || {
        ${pkgs.libnotify}/bin/notify-send "MATLAB" "Building the container image, this takes a few minutes" || true
        build
      }
      # udisksctl mounts under /run/media/$USER; rslave so drives mounted after
      # start show up too. Only bound if the dir exists (udisks makes it on first mount).
      media=""
      [ -d "/run/media/$USER" ] && media="-v /run/media/$USER:/run/media/$USER:rslave"
      # Host user and home, host network (licence is tied to the host's name and MAC),
      # X11 through xwayland-satellite's socket (MATLAB runs on xcb), GPU for OpenGL.
      exec podman run --rm --name matlab-box $tty \
        --userns=keep-id --user "$(id -u):$(id -g)" \
        --network host --ipc host --security-opt label=disable \
        --hostname "$(cat /proc/sys/kernel/hostname)" --device /dev/dri \
        -v "$HOME:$HOME" -w "$HOME" -e HOME -e USER \
        $media \
        -v /tmp/.X11-unix:/tmp/.X11-unix -e DISPLAY -e QT_QPA_PLATFORM=xcb \
        ${image} "$@"
    }

    case "''${1:-run}" in
      build) build ;;
      shell) run_in_box -it bash ;;
      run) run_in_box "" ${matlabDir}/bin/matlab -desktop ;;
      *) echo "usage: matlab-box [run|shell|build]" >&2; exit 2 ;;
    esac
  '';
in
{
  home.packages = [ matlabBox ];

  xdg.desktopEntries.launch-matlab = {
    name = "Launch Matlab";
    genericName = "Technical Computing";
    exec = "${matlabBox}/bin/matlab-box run";
    icon = "${matlabDir}/bin/glnxa64/cef_resources/matlab_icon.png";
    terminal = false;
    categories = [
      "Development"
      "Science"
      "Math"
    ];
    settings.StartupWMClass = "MATLAB R2025a";
  };
}
