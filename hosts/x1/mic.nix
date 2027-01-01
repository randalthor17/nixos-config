{ pkgs, ... }:

# Internal microphone: Lenovo/Fortemedia's own Windows mic processing (FMAPO64.dll, "SAMSoft": beamforming,
# noise suppression with noise classification, voice tracking, gain control), run on Linux by fmhost/fmpw
# (pkgs/fmhost):
#
#   Mic1 (4-channel DMIC array, raw)
#     -> fmpw (user service):
#          linear echo canceller (speexdsp, 4 mics, 512 taps; reference: the speakers' monitor after the Dolby
#          chain, delayed 44 ms; no residual-echo suppressor, so the voice and the inter-mic phase stay intact)
#          -> FMAPO in COMMUNICATIONS mode at 16 kHz, 10 ms blocks
#          -> mild residual-echo suppression on the mono result (speexdsp, echo only, at most -12 dB; -6 dB while
#             the talker speaks): turns down the warbling FMAPO's noise suppressor makes of the leftover echo.
#             FMPW_RES = "0" in the environment below switches it off.
#     -> "X1 Microphone", the default source
#
# Echo: with the speakers loud only ~10 dB of their sound is removed (they distort, which a linear filter can't
# model; measured); the rest reaches FMAPO, whose noise suppression handles steady sounds better than music.
# The voice stays natural while sound plays. Variant A (WebRTC AEC3 after Fortemedia: much less speaker sound, but
# a muffled voice during loud playback) is saved, not imported, in mic-webrtc-aec.nix.
# Order matters: an echo canceller with per-channel suppression in front of FMAPO destroyed the inter-mic phase
# (outer-pair coherence 0.11 -> 0.02), and the beam then only worked straight on.
#
# Fortemedia's own echo canceller isn't used: on Windows it gets the speaker reference from Realtek's driver
# (IRtkSpkrRefSignal), which doesn't exist here.
#
# The DLL and Lenovo's data files are proprietary and not in this repo. The service reads them from
# ~/.local/share/fmhost (windows/system32/fmapo64.dll, windows/system32/drivers/samsfp*.dat, rtmicar.dat,
# samsfpi.dat, configuration.tf), copied from the Windows install's DriverStore (fmapo.inf_amd64_* and
# oemxaudioextfm_th_17aa2293.inf_amd64_*), and doesn't start without them.
# The earlier open chain (pkgs/x1-beamformer + DeepFilterNet) is unused but kept as a fallback.
let
  fmhost = pkgs.callPackage ../../pkgs/fmhost { };
  mic = "alsa_input.pci-0000_00_1f.3-platform-skl_hda_dsp_generic.HiFi__Mic1__source";
  speaker = "alsa_output.pci-0000_00_1f.3-platform-skl_hda_dsp_generic.HiFi__Speaker__sink";
in
{
  systemd.user.services.x1-fortemedia-mic = {
    description = "Fortemedia SAMSoft mic processing for the X1 Carbon 7th (FMAPO64.dll via fmhost)";
    after = [
      "pipewire.service"
      "wireplumber.service"
    ];
    partOf = [ "pipewire.service" ];
    wantedBy = [ "pipewire.service" ];
    unitConfig.ConditionPathExists = "%h/.local/share/fmhost/windows/system32/fmapo64.dll";
    environment = {
      FMHOST_ROOT = "%h/.local/share/fmhost";
      FMPW_SOURCE = mic;
      FMPW_REF = speaker;
      FMPW_NAME = "x1_mic";
      FMPW_DESC = "X1 Microphone";
      FMPW_PRIORITY = "2500";
    };
    serviceConfig = {
      ExecStart = "${fmhost}/bin/fmpw";
      Restart = "on-failure";
      RestartSec = 2;
    };
  };
}
