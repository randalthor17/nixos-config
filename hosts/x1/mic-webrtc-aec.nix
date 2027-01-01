{ pkgs, ... }:

# NOT IMPORTED. Saved variant "A" of the X1 mic chain: WebRTC AEC3 after Fortemedia.
#
#   Mic1 -> fmpw (FMPW_AEC=0, FMPW_NAME=x1_mic_fm, FMPW_DESC="X1 mic (Fortemedia)", FMPW_PRIORITY=100)
#        -> this echo-cancel module -> "X1 Microphone"
#
# Removes much more speaker sound than the linear canceller inside fmpw (variant B, the one in use), but with the
# speakers loud it muffles the voice while both are active: the laptop speakers distort, so only ~10 dB of echo is
# linear, and AEC3's suppressor removes the rest band by band, voice included.
# To use it: import this file from hosts/x1/default.nix and set the fmpw environment above in mic.nix.
let
  speaker = "alsa_output.pci-0000_00_1f.3-platform-skl_hda_dsp_generic.HiFi__Speaker__sink";
  conf = ''
    context.modules = [
        {   name = libpipewire-module-echo-cancel
            args = {
                library.name = aec/libspa-aec-webrtc
                monitor.mode = true
                audio.channels = 1
                audio.position = [ MONO ]
                aec.args = {
                    webrtc.high_pass_filter = true
                    webrtc.noise_suppression = false
                    webrtc.gain_control = false
                }
                capture.props = {
                    node.name = "x1_mic_aec_in"
                    target.object = "x1_mic_fm"
                    node.passive = true
                }
                source.props = {
                    node.name = "x1_mic"
                    node.description = "X1 Microphone"
                    priority.session = 2500
                }
                sink.props = {
                    node.name = "x1_mic_aec_ref"
                    target.object = "${speaker}"
                    audio.channels = 2
                    audio.position = [ FL FR ]
                    # WirePlumber reroutes every stream aimed at the speaker sink into the Dolby smart filter
                    # (dolby-speakers.nix), which would make the reference the unprocessed input. Members of that
                    # filter's link group are exempt, so this links to the hardware sink's monitor instead.
                    node.link-group = "Dolby_Dynamic_Balanced_smart_filter"
                }
            }
        }
    ]
  '';
in
{
  services.pipewire.configPackages = [
    (pkgs.writeTextDir "share/pipewire/pipewire.conf.d/61-x1-mic-webrtc-aec.conf" conf)
  ];
}
