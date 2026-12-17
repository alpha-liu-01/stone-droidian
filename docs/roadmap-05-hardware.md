# Stage 5: carried-over hardware support

Stage 5 of the route in `docs/feasibility.md`: install stone-ut's hardware support (`carryover/`) on Droidian, adapted to Droidian's services, starting from the stage 4 phone (phosh, Wi-Fi, brightness and flashlight work).

## Decisions

- **Order:** audio, then the modem (calls need audio), then Bluetooth, then GNSS. Wi-Fi already works (stage 4). Items 1–10 cover that, plus what came up on the way. The rest of stone-ut's hardware stages (its `docs/roadmap-hardware.md` and `roadmap-hardware-2.md`, and the hardware parts of `roadmap-release.md`) follows as items 11 to 25, in the fix order given there.
- **Adopted files move** from `carryover/rootfs-overlay/` to `rootfs/overlay/`, changed as Droidian needs. `carryover/` keeps only what isn't adopted yet.
- **Live first, then the overlay.** `tools/phone-push <paths>` copies overlay files onto the running phone, root-owned, at the same paths the next image build installs them to.
- **Droidian's hooks where there are any.** Example: the sound card goes in through `pulseaudio-config-droid`'s `/etc/pulse/arm_droid_card_custom.pa`.

## 1. Audio

Goal: speaker, earpiece, headphones and the microphone through PulseAudio.

### Implementation notes

Before (stage 4 phone): PulseAudio (Droidian 14.2, a user service) crash-looped.
- `module-droid-card` can't parse the vendor's `audio_policy_configuration.xml` (`AUDIO_OUTPUT_FLAG_SPATIALIZER`, line 141).
- `module-droid-hidl` then aborts in `pa_dbus_protocol_unregister_extension` ("Couldn't get hw module functions, is module-droid-card loaded?").

**Not the droid modules.** stone-ut found that the HAL route can't work here: the real audio HAL is the 32-bit `audio.primary.holi.so`, and a 64-bit PulseAudio only loads the empty AOSP `audio.primary.default.so`. Even after the policy file was cleaned up, droid-card 30 called an empty HAL vtable slot (stone-ut `docs/roadmap-hardware.md` item 3). So stone-ut's UCM card is used instead. It was transcribed from the vendor's `mixer_paths_qrdsku1.xml` and plays on MultiMedia5.

Files (`rootfs/overlay/`):
- `etc/pulse/arm_droid_card_custom.pa` (new): `module-alsa-card` with `use_ucm=1` on `holiqrdsku1sndc`, `sink.primary` and `source.primary` as defaults, and a 4×10 ms buffer. Droidian's `default.pa` includes this file in place of `module-droid-card`.
- `etc/pulse/stone.pa` (new): Droidian's `default.pa` with only the `module-droid-hidl` block removed. There is no way to skip that module from the include. It is used through `PULSE_SCRIPT`.
- `etc/systemd/user/pulseaudio.service.d/zz-stone-audio.conf`: `ALSA_CONFIG_UCM2=/usr/share/stone/ucm2` and `PULSE_SCRIPT=/etc/pulse/stone.pa`. UT's version pointed `PULSE_SCRIPT` at a UT-specific script; `stone-touch.pa` stays in stone-ut.
- From `carryover/`, unchanged:
  - `etc/alsa/conf.d/50-stone.conf` (the `stone_mm5` pass-through PCM);
  - `usr/share/stone/ucm2/`;
  - `etc/udev/rules.d/71-stone-pulseaudio.rules` (udev-detect leaves the built-in card and `StoneJack` alone).
- `tools/phone-push` (new) to install overlay files on the running phone.

Notes:
- alsa-lib 1.2.14's simple mixer can't load this card ("Unable to load mixer: No such device"). The 3008 controls are all readable through the control interface. PulseAudio carries on with software volume, as on UT.
- Closing an ADSP PCM makes the kernel warn `pm_qos_remove_request() called for unknown object`. This is the vendor driver and is harmless.
- PulseAudio warns that `module-rescue-streams` is obsolete. It is in Droidian's file and is left there.

### Events

- 11:10: pushed. PulseAudio has `sink.primary` (Speaker, Earpiece, Headphones, USB, Bluetooth) and `source.primary` (Mic, Headset, USBMic, BluetoothMic). Active profile "Voice Call", the card's only verb, which media uses too. Headphones and Headset show "not available" with nothing plugged in, so jack detection works.
- 11:12: `paplay` played the alarm chime three times on `[Out] Speaker`. The user heard it, and says sound in the UI works, and the input level meter follows their voice. Recording quality isn't checked yet (Droidian ships no recorder app). The earpiece and headphones are left for item 2 and later.

## 2. Modem: SIM, data, calls, IMS

Goal: the SIM, mobile data, calls with audio both ways, and IMS (VoLTE).

### Implementation notes

Before (stage 4 phone): ofono 1.29 (Droidian `next`, ofono-binder-plugin 1.1.25 with `ofono-binder-plugin-ext-qti`) saw both slots with their IMEIs and read the SIM in slot 1 (Fizz, MCC 302 MNC 500). Both modems were `Online = 0`.

**ofono settings.** `etc/ofono/binder.d/20-stone.conf` (new) sets `radioInterface = 1.5` and `extPlugin = qti` in `[Settings]`, so they apply to every slot. Droidian's `binder.conf` already has the slot paths, and stone-ut's copy is dropped.

**netd stub** (`usr/lib/stone/netd-stub.py`, `etc/systemd/system/stone-netd-stub.service`). Without an `INetd`, the vendor's `netmgrd` never finishes starting, and qcril's data module (DSI) never initializes (stone-ut item 5). Started by hand on the running phone, it registered, and `netmgrd` called `createOemNetwork` within a second.
- **Ordering.** UT ordered it after `lxc-android-config.service`. Here it is `After=dev-binderfs.mount`, `Before=lxc@android.service ofono.service`, so it is waiting before the container starts.
- **libgbinder doesn't notice a late service manager.** On a cold boot the stub starts about 6 s before `hwservicemanager`. libgbinder 1.1.45's `ServiceManager` made before then kept saying "not present" (and the presence callback never fired), while a fresh object saw it at once. The stub now makes a new object every 0.5 s until it has registered.
- **Freeing the replaced objects segfaults libgbinder,** so they are kept in a list.
- **Cold boot result:** "waiting" at 4.1 s, registered at 10.1 s, and `netmgrd`'s first call at 20.7 s.

**mobile-power-saver froze it.** Droidian's `mobile-power-saver` (with `mobile-power-saver-droidian-phosh`'s `suspend-services=true`) freezes the cgroup of every system service not on its list while the screen is off. Fourteen were frozen, the stub, polkit, upower, udisks2, geoclue and nfcd among them, so `systemctl daemon-reload` took 32 s and some commands hung.
- `usr/share/glib-2.0/schemas/20_stone_mobile_power_saver.gschema.override` repeats Droidian's two lists and adds `stone-netd-stub.service` (system) and `stone-call-audio.service` (user). An override replaces a list rather than merging.
- `setup-stone.sh` runs `glib-compile-schemas`.

**One slot.** ofono2mm (ModemManager on Droidian) exports every ofono modem at the same path, `/org/freedesktop/ModemManager1/Modem/0` (`self.i` never increments in `main.py`). So only one modem reaches ModemManager, and with both slots it was the empty `/ril_1`.
- An `ExpectSlots` in a later file doesn't remove `[slot2]`.
- `setup-stone.sh` therefore sets Droidian's `10-binder-dual-sim.conf` aside with a local `dpkg-divert` (to `.stone-off`). ofono now has only `/ril_0`.
- Cost: a SIM in slot 2 is not used. Patching ofono2mm to pick the slot that holds a SIM is the alternative, if that matters.

**ofono2mm start-up.** ofono briefly reports `Present = false` while it reads the SIM. If ofono2mm caches the SIM properties then, it marks the modem failed ("SIM missing"). When the SIM appears, its change handler raises `KeyError: 'PinRequired'`, and the modem stays failed until ofono2mm is restarted.
- `usr/lib/stone/wait-ofono-sim.sh` waits (at most 60 s) for `PinRequired`.
- `etc/systemd/system/ModemManager.service.d/zz-stone-wait-sim.conf` runs it as `ExecStartPre`, `After=ofono.service`.

**APN and roaming.**
- Droidian's ofono provisions from its own database and gave Vidéotron's `media.videotron` (UT's apndb drop-in doesn't apply: no `ofonod-wrapper`). On Droidian the APN comes from the NetworkManager mobile broadband connection, and ofono2mm writes it into ofono's context. A connection `Fizz` with `gsm.apn mobile.bm` was made (what Settings → Mobile network does).
- The phone often registers on Bell's network (MNC 610, "Fizz EXT"), where `Status = roaming`. ofono's `RoamingAllowed` was off, so it wouldn't attach. It was turned on, as on UT. It is saved per SIM in `/var/lib/ofono/302500911270181/gprs`.
- `carryover/`'s `zz-stone-apndb.conf` and `apndb-mvno.conf` are not adopted.

**What the radio said.** With ofono's binder debug output on (a runtime drop-in), `setupDataCall_1_5` came back with status 2190, `INVALID_EMM_STATE` (AOSP `radio/1.4/types.hal`).
- The request carried access network 3 (EUTRAN) while the phone was registered on HSPA.
- ofono-binder-plugin never sends `setInitialAttachApn`, `setDataProfile` or `setDataAllowed`, only `setRadioPower` and `setupDataCall`.
- After the reboot that followed, the same request worked on HSPA, so this was the modem's state after repeated ofono restarts, not a constant failure.

**Call audio** (`usr/lib/stone/call-audio-router.py`, `call-audio.sh`, `voice-pcm-hold.py`, `ctl-write.py`, `call_volume.py`, `etc/systemd/user/stone-call-audio.service`, enabled with `systemctl --global`). These are from `carryover/`, with three changes:
- **`pactl -f json`** came with PulseAudio 16. With Droidian's 14.2 the router saw no `sink.primary` and ran its fallback, its own `sink.speaker` and UCM set directly. Calls had audio, but it didn't follow port changes. `pactl_json()` now parses the text listing (`LC_ALL=C`) into the same fields.
- **The earpiece after a call.** At a call's start something (callaudiod, or Calls through it) moves `sink.primary` to `[Out] Earpiece`, and nothing moves it back. lomiri-telephony-service did that on UT. The router's `leave_usb_port()`, which already moved off the USB port outside calls, now also moves off the earpiece: to the headphones if plugged in, otherwise the speaker.
- **`ConditionUser=!root`**, as `pulseaudio.service` has. Enabled globally, the unit also started in root's user manager (an ssh session as root). That copy had no PulseAudio and drove the card on its own.

### Events

- 11:24: the stub registered when started by hand; `netmgrd` called it at once.
- 11:25: reboot. Data still failed: ModemManager had the empty `/ril_1`, the stub was frozen by mobile-power-saver, and it hadn't registered before that.
- 11:34 and 11:36: the stub kept "waiting" on a cold boot, then segfaulted when making a new object. Fixed as above.
- 11:39: one slot. `/ril_0` enabled, registered on Fizz's LTE.
- 11:41 to 11:51: NetworkManager "missing data port"; ofono's own activation failed with 2190; the phone had moved to Bell's HSPA in roaming.
- 11:56: after a reboot, ofono2mm was "failed" (`KeyError: 'PinRequired'`). After a restart of it, data connected on HSPA (`rmnet_data1`, 100.94.54.87/28, ping 230 ms).
- 12:01 and 12:06: two more reboots, for the ofono2mm wait. Data now connects by itself, about 48 s after boot.
- 12:09: first call (3G). The user heard the other side on the earpiece and the speaker. The router ran its fallback because of `pactl -f json`.
- After the call the phone was on LTE, and IMS registered (`Registered`, `VoiceCapable`, `SmsCapable`; `sip:+1…@ims.mnc500.mcc302.3gppnetwork.org`).
- 12:17: second call, most likely over VoLTE (IMS registered, on LTE). Audio both ways, mute and the speaker switch work (user). After the hang-up the sink stayed on the earpiece; fixed as above, and the router moved it back to the speaker at once.

## 3. Network stability and call routing (follow-up)

The user's report after item 2:
- IMS (VoLTE) drops after mobile data is switched off and on.
- 4G isn't stable at the same spot where UT stayed on 5G.
- After the earpiece fix, calls also start on the speaker.

### Implementation notes

**Calls on the speaker.** `leave_usb_port()` ran whenever there was no call, and callaudiod selects the earpiece just *before* ofono reports the call. So the router moved every new call to the speaker. The earpiece rule is now `leave_earpiece_after_call()`. It runs 1.5 s after the last call ends (the `had_calls` → no calls transition in `evaluate()`), and only if the sink is still on the earpiece.

**The data toggle turns the radio off.** In ofono2mm, `Enable(false)` sets ofono's `Online = false` (`mm_modem.py` 543, 677). Phosh's mobile data toggle disables the modem, so switching data off drops registration and IMS, and switching it on registers from scratch. On UT the switch only stopped the data context. This is Droidian's (ofono2mm's) behaviour.

**The plugin version.** Droidian's `next` has ofono-binder-plugin 1.1.25 (newer in neither `next` nor the 101 snapshot). UT ran UBports' 1.1.33 (stone-ut `tested-versions.txt`), with `ext-qti` 0.0.1 and libgbinder 1.1.52. Upstream's release notes for 1.1.26 to 1.1.33 (GitHub tags) include:
- 1.1.28: "Set initial attach APN after the SIM is inserted". 1.1.25 never sends one (item 2's debug log: only `setRadioPower` and `setupDataCall`), so the modem attaches LTE with whatever it has stored.
- 1.1.29: "Refactored signal strength measurement". On LTE ofono reports `Strength = 1`, at a spot where UT showed full 5G.
- 1.1.30: "Fix 5G indication".

State logged every 5 s for two minutes (until mobile-power-saver froze the logger with the screen off): registered on LTE, MNC 490 ("Fizz", the network UT measured 5G on), `Strength = 1`, IMS not registered, attached.

**Building 1.1.33.**
- Droidian's fork (`droidian/ofono-binder-plugin`, branch `group/next/upgrade-gbinder`, 1.1.25 = commit `9b9e8bd`) replaces MCE with logind and ConnMan with NetworkManager, and has AIDL radio support. A merge of upstream's 1.1.33 tag conflicts in six files, around upstream's 1.1.29 API refactor.
- Plain upstream 1.1.33 instead (tarball SHA256 `913297b1…`). It links libmce-glib (in Droidian's archive), and `deviceStateTracking=none` keeps it from using MCE or ConnMan.
- Built on the phone: build-essential, pkg-config, and the `-dev` packages. `ofono-dev`, `libgbinder-dev` and `libgbinder-radio-dev` came from `next` as files matching the installed libraries; `next` as an apt source would upgrade the Debian base.

**The package cache and redirects.** releases.droidian.org answers files under `debian/` with a relative redirect, `Location: /file/<sha256>/<name>`. apt-cacher-ng 3.7.4 takes the first path component as a host name and returns "503 Host not found" for files it hasn't cached yet; which files fail differs from run to run.
- `rootfs/build.sh` now leaves the cache off unless `STONE_APT_CACHE=1`.
- `tools/phone-apt` (apt on the phone through the cache) is only for a phone without network; with Wi-Fi, apt runs on the phone directly.

**1.1.33 doesn't build against Droidian's libraries.** Upstream 1.1.33 needs libgbinder's parcelable API (`gbinder_writer_start_parcelable` and the like; UT had libgbinder 1.1.52, Droidian has 1.1.45) and libglibutil's `gutil_source_remove` (Droidian has 1.0.70). Only its extension library compiled. The user chose to test the attach APN by hand, then backport that fix alone.

**The attach APN by hand.**
- Droidian's 1.1.25 has the attach-APN logic. It sends when LTE or NR is allowed, the radio is on, ofono's GPRS atom exists and no data-profile request is in flight, and it takes the APN from the internet context.
- At start-up it never got there in this session's logs.
- Switching `TechnologyPreference` to `umts` and back to `nr` flips "need" from false to true. That made ofono send `setInitialAttachApn_1_5` at 13:20, with a response from the modem.
- The 4 minutes after (polled over ssh): Bell LTE (610, strength 40), Bell HSPA (610, 55), then from 13:22 Fizz (490), `Technology = lte`, `Strength = 1`. IMS not registered throughout; it was still unregistered at 13:28.

**IMS on network 490.** The QTI extension logs `QtiRadioRegInfo state:1 … error_code:0` (not registered, no error) in a loop, and sets `Registered = 0`. Earlier today, on Bell's 610, IMS did register. `Strength = 1` appears only on 490, which looks like 5G NSA (LTE plus NR) misread by 1.1.25 (upstream 1.1.29 and 1.1.30).

**ext-qti.** Droidian's build is upstream as of 2026-05-13. UT ran UBports' 0.0.1 (built 2026-10-23). UBports' GitLab (`ubports/development/core/hybris-support/ofono-binder-plugin-ext-qti`) has since then, among others:
- `ba005f3d` (2026-09-26) "qti_oem_hook: tell qcril the telephony UI is ready" (the "atel-ui-status" branch);
- AIDL IImsRadio support; hangup and SMS response-code fixes;
- in December, more IMS call and SMS fixes.

The first is the likeliest IMS difference between UT and this image.

**Backport built and installed.** Upstream `2effb9c` (1.1.28: send the attach APN only once the SIM card is present; 3 lines) applied cleanly onto Droidian's `9b9e8bd`.
- Built on the phone with Droidian's packaging (`dpkg-buildpackage -b`) as `1.1.25-1~git20260513163533.9b9e8bd.next.upgrade.gbinder+stone1`. Installed `ofono-binder-plugin` and `libofonobinderpluginext`.
- The phone's `/etc/apt/preferences.d/50-stone-next` now pins those two at the `+stone1` version. At 1003 the old 1.1.25 pins would have downgraded them on the next `apt upgrade`.
- At ofono start (13:30) it still sent no attach APN. Every trigger at start-up comes before ofono has settings for the internet context (`ofono_gprs_context_settings_by_type` returns nothing), and none comes after. Data connected as before.
- The fix is in place but doesn't change the boot sequence on this phone.

**ext-qti backport.** UBports `ba005f3d` cherry-picked onto Droidian's `599bb59`. One conflict in `qti_slot.c` (Droidian's `qti_radio_ext_new(radio->dev, radio_slot)` kept, the new `qti_oem_hook_new()` added). Its commit message is about qcril's boot-time power-saving state, which holds USSD replies and incoming SMS until the telephony UI reports ready. IMS registration isn't mentioned.
- Built on the phone (`0.0.0+git20260513172526.599bb59.next.upgrade.gbinder+stone1`, after installing the `+stone1` `libofonobinderpluginext-dev`). Installed and pinned like the plugin. ofono and ModemManager restarted at 13:47. `IQtiOemHook/oemhook0,1` are registered.
- IMS afterwards: the extension *requests* registration ("Setting registration state 0", 0 being `REGISTERED` in `qti_radio_ext_reg_state()`), and the modem answers `QtiRadioRegInfo state:1 … error_code:0` (not registered, no error). Still on network 490, LTE, `Strength = 1`.
- So the refusal is inside the vendor's IMS stack (qcril, imsdaemon). Their logs aren't readable here: logd only shows the kernel buffer, the same Android 14 logd problem stone-ut fixed (`carryover/`: `stone-logd-watchdog`, `usr/bin/logcat`).

The patches are in `rootfs/patches/` (README), the `.deb`s and sources in `debs-stone/` on the build drive. `rootfs/build.sh` doesn't install them yet.

**The lock screen hung on "checking" (13:16 to 13:49).** The ofono restart for the attach-APN test (13:15:59) crashed `mobile-power-saver` (the user service, SIGSEGV at 13:16:01) while the screen was off. Its system helper `mps-freezed` stayed in screen-off mode: 57 cgroups frozen (`gnome-keyring-daemon` and `fpd-unlockd` among them, which the lock screen's PAM check waits on), and the CPU governors on powersave.
- Restarting the service didn't thaw anything. Writing 0 to every frozen `cgroup.freeze` under `system.slice` and `user.slice` did.
- This only happens when ofono restarts while the screen is off, which normal use doesn't do. During debugging, check `mobile-power-saver` after any ofono restart.

**The speaker button worked backwards on the next call.**
- The user's report: the call started on the earpiece and switching worked. But the following call started on the speaker; the first tap on the speaker button kept the speaker, the second chose the earpiece. Calls still fell back to 3.5G (IMS unregistered, so circuit-switched).
- callaudiod (Droidian's 0.1.10, `cad-pulse.c`) handles a card with a "Voice Call" UCM profile by switching the card **profile**, `HiFi` ↔ `Voice Call`, at the start and end of a call. It leaves the port to the profile's highest priority. Only a card without such a profile gets its ports switched.
- stone-ut's UCM card had a single verb, "Voice Call" (lomiri-telephony-service needed that name). So at a call's start callaudiod found "nothing to be done", and after it its "disable speaker" step chose the highest non-speaker port, the earpiece. The router's after-call move to the speaker then left callaudiod with a wrong speaker state.
- Fix: two verbs.
  - `usr/share/stone/ucm2/stone/common.conf` holds the verb setup and every device except the earpiece.
  - `HiFi.conf` (earpiece priority 100, below the speaker's 300) and `VoiceCall.conf` (earpiece 350, below headphones' 400) each `Include` it and define the earpiece.
  - `stone.conf` lists both, and `arm_droid_card_custom.pa` starts in `HiFi`.
  - The router's `leave_earpiece_after_call()` is removed again.
- Checked with `alsaucm -c hw:0` (both verbs and all devices parse) and by switching profiles in `pactl`: `Voice Call` gives `[Out] Earpiece` and `HiFi` gives `[Out] Speaker`. `sink.primary` keeps its name, and the router follows.

## 4. IMS registration

Goal: find why IMS doesn't register on network 490, where UT had VoLTE and VoNR.

### Implementation notes

**Android's log works on this boot.** logd answers `getLogSize` as root, and `logcat -b all` has the radio and main buffers. Item 2's "only the kernel buffer" was a grep filter, not the logd deadlock stone-ut's `logd-watchdog` handles. Captures are on the build drive, `phone-logs/ims-20261213/`.

**ims_rtp_daemon restart loop.** It exits at once ("qpDplMainLoop : DPL Initialize Failed"; it needs Android's IMS framework for its configuration), and init restarts it all boot long. Each instance asks `imsd` for the `linklocal` PDN and leaves; the reference count had passed 1300. Its spam also pushed `imsd`'s older lines out of the log. stone-ut's disabled service file is adopted as `rootfs/overlay/usr/lib/droid-vendor-overlay/etc/init/ims_rtp_daemon.rc` (from `carryover/`). On UT, IMS stayed registered and calls and SMS worked without the daemon. On the running phone it was stopped with `stop vendor.ims_rtp_daemon`; the overlay file applies from the next boot.

**The IMS PDN never completes.** After an IMS `Register()` through ofono, `imsd` shows the same 2-minute cycle over and over:
1. The modem's IMS client asks for a PDN (`QMI_IMS_DCM_PDP_ACTIVATE_REQ`, APN `ims`, IPv6, AppId 21).
2. `imsd` gets a CNE handle and a DSI handle (profile -65534) and starts the call ("PDN bring up request initiated").
3. DSI event 18: most likely "WDS connected", meaning the modem has the bearer.
4. Nothing more for 122 s, never "PDN connected" (event 1).
5. Event 19 (MTU), then event 2 (no net): "PDN Disconnected: Couldn't be retried, reason code 2000"; `imsd` reports `pdp_error 13` to the modem.
6. 5 s later, a new request.

Without the PDN, IMS can't register. Between event 3 and event 1, `netmgrd` should report the kernel interface (an `rmnet_data`, a different one each round) as configured. Its binary has a "Waiting for IP %d Newaddr on link %d" path, which waits for the kernel to report the interface address.

**Cause: IPv6 forwarding on when `netmgrd` starts.** `lxc-net` (line 69 of `/usr/libexec/lxc/lxc-net`) writes 1 to `net.ipv6.conf.all.forwarding` early in boot, then fails on the missing ip6tables `nat` table. Its `lxcbr0` bridge is never used, because the Android container has `lxc.net.0.type = none`. Setting forwarding to 0 on a running phone changed nothing, and neither did `accept_ra=2` on the IMS interface. `netmgrd` sets `addr_gen_mode=1` and `accept_ra=0` on it, plus a link-local address built from the network's interface identifier. Only a boot that already had forwarding at 0 when `netmgrd` started fixed it. So `netmgrd` seems to read the setting once, at startup; which code path it changes is not visible.

**Fix:** `setup-stone.sh` runs `systemctl mask lxc-net.service`. With that mask on the phone, rebooted 2026-12-13 15:51:
- `imsd`: "PDN bring up request successful", interface `rmnet_data1`, a global 2607:… address, about 60 ms after the request (event 18, then event 1, `NET_IS_CONN`).
- ofono: `QtiRadioRegInfo state:0` (REGISTERED, LTE) at 15:52:09. ofono's `IpMultimediaSystem` shows `Registered`, `VoiceCapable` and `SmsCapable` all true on network 490.
- Once after boot, the modem dropped the PDN itself after 90 s (`PDP_DEACTIVATE_REQ`, then reason 1008) and reported NOT_REGISTERED at 15:56:51. ofono asked again, and it was REGISTERED 4 s later. From then on the PDN and the registration both held; checked at 16:09.

Evidence: one boot with the fix against several earlier boots without it. A second reboot would confirm it. The 12:18 registration on Bell's 610, with forwarding on, means the dependency isn't absolute; perhaps a boot-order race decides whether `netmgrd` or `lxc-net` runs first.

**`netmgrd` logging.** libdsutils reads `persist.vendor.net.logmask`. Setting it to 3 and rebooting added nothing: `netmgrd` still logs only its netd-client lines (`QC-NETMGR-LIB`), and the rest goes to Qualcomm's diag channel. The property was removed again. `netmgr_config.xml` has a disabled `cmd_logging_config` that would log the commands `netmgrd` runs to a file, if this ever needs a closer look.

**VoLTE call:** it stays on 4G (user test, 2026-12-13).

**Drops back to 3G: mobile-power-saver.** Boot of 16:25, with ofono's binder debug on (`phone-logs/ims-20261213/ofono-dbg-boot3.txt`):
1. IMS registered on 490 LTE.
2. mobile-power-saver logged "Modem powersave: Dozing" and set `TechnologyPreference` to umts. ofono sent `setPreferredNetworkTypeBitmap` 0x38e0e (no LTE or NR), and IMS went NOT_REGISTERED.
3. One second later mps logged "Low signal, disabling modem powersave" and set nr back. 490 LTE reports strength 1, so the low-signal check triggers.
4. ofono sent the bitmap again together with `setInitialAttachApn` ("mobile.bm"). The re-attach got `registrationFailed`, packet-data domain, cause 9 ("UE identity cannot be derived by the network"), and the modem settled on 302-610 ("Fizz EXT") UMTS. It came back to 490 LTE minutes later, and IMS registered again.

The mps bug (`user/modem_ofono.c`, `on_modem_ofono_device_ready()`; unchanged from 0.9.7 to 0.9.10):
- When Wi-Fi connects, `on_connection_type_wifi()` sets the powersave flag even with `radio-power-saving` false. Only applying it right away is guarded by that setting.
- Whenever ofono's RadioSettings interface appears, `on_modem_ofono_device_ready()` applies the flag without checking the setting. It picks the lowest technology not blacklisted (2G is blacklisted), which is umts.
- RadioSettings appears at boot and again every time the radio comes back online. So with Wi-Fi up, every boot and every WWAN off/on put the modem on 3G-only, whatever the user's settings say (seen again at 19:27, 19:29 and 19:42).
- Fix: `rootfs/patches/mobile-power-saver/0001-…` checks the setting there.

**WWAN switches.** Phosh's mobile network tile, the switch in Settings and airplane mode all set NetworkManager's `WwanEnabled`. NetworkManager is the only program here that calls ModemManager `Enable`/`Disable` (checked with `strings` on Phosh, gnome-control-center, gsd-wwan, gsd-rfkill and NetworkManager's wwan plugin). Turning WWAN off is meant to turn the radio off, as on a ModemManager modem, so ofono2mm's `Enable(false)` → ofono `Online=false` stays. Phosh 0.49 also ships a mobile-data quick setting plugin (`libphosh-plugin-mobile-data-quick-setting.so`) that only switches the data connection.

Traced with `dbus-monitor` and `nmcli radio wwan off` / `on` (19:27):
1. NetworkManager calls `Enable(false)`. ofono2mm sets ofono `Online=false`, which took about 15 s.
2. While ofono is still going offline, ofono2mm recomputes its state from the old `Online=true` and reports Connected again. NetworkManager then sees the modem as enabled, so switching WWAN back on sends no `Enable(true)`.
3. When `Disable` returns, NetworkManager asks for `SetPowerState(LOW)` (`nm-modem-broadband.c`, `modem_disable_ready()`). ofono2mm's `SetPowerState()` sets `Online` from an undefined variable, so it does nothing, and the radio stays off. NetworkManager keeps "connecting" until something calls `Enable(true)`.

Fix: `rootfs/patches/ofono2mm/0001-…`. ofono2mm reports DISABLING/ENABLING until ofono has applied the change, serializes `Online` changes, and, like ModemManager, refuses `SetPowerState` OFF/LOW while the modem is enabled. Tested on the phone with the patched `mm_modem.py` (19:41), WWAN back on 3 s after off: Connected → DISABLING; NetworkManager sent `Enable(true)` during the transition; DISABLED → ENABLING → `Online=true`; the late `SetPowerState(LOW)` was refused; registered and connected.

The IMS drop 300 ms after Phosh's switch (16:11:52) is the radio going offline, not the context. Deactivating `/ril_0/context1` alone left IMS registered (16:38). The ofono "Setting registration state 0" right after it is ext-qti asking to register again (0 = REGISTERED).

**After both fixes** (+stone1 mobile-power-saver and ofono2mm installed and pinned; reboot at 19:51 with Wi-Fi up): mobile-power-saver no longer sets umts, and on 490 LTE IMS registered. mps still logs "Technology preference: nr" once at startup: it replays its settings when it starts, and with `radio-power-saving` off, `reset_powersave()` sets the highest technology. That causes no re-attach when nr is already set, but it overrides a network mode picked in Settings at every login. Not patched.

WWAN off/on at 19:53:46 → 19:53:49: the radio came back (Disabling → Disabled → Enabling → Registered, 16 s) and mps left the preference alone. The modem still ended on 302-610 HSPA without IMS, because of 5G standalone attempts. `registrationFailed`, packet-data domain, decoded from ofono's binder dump:
- 19:53:11, before the switch: cause 9. The modem dropped the IMS PDN at the same moment (`PDP_DEACTIVATE_REQ`, reason 1008). This matches the drop 90 s after boot noted above (15:56:51).
- After the switch: cause 27, six times in 15 s. In 5G NAS (TS 24.501), 5GMM cause #27 is "N1 mode not allowed". The IMS PDN came up twice, and the modem dropped it each time (reasons 219 and 36).

With `TechnologyPreference = lte` (19:57) the rejections stopped, but IMS PDN activations then timed out after about 2 min (reason 2000), possibly network throttling after the retries. Fixed by limiting 5G to NSA, item 6.

**Open:**
- ~~Remove the temporary ofono debug drop-in~~: removed from the phone 2026-12-13 (it was never in the image).
- ~~ext-qti oem-hook "not available"~~: item 9.
- With the screen off, mps froze polkit and other services, and `systemctl daemon-reload` hung (16:20). `systemctl reboot` still worked.

## 5. Boot stuck at a black screen (APEX loop race)

On the boot of 2026-12-13 20:10, the screen stayed black after the Droidian logo. `android-mount.service` had failed: `droidian-apex mount --all` (droidian-apex-manager) could not mount `com.android.media.swcodec.apex` ("Resource temporarily unavailable"), so `mount-android.sh` stopped and the Android container started without its APEXs: no composer, no radio HAL, no sensors. The kernel logged `loop_set_status: loop6 () has still dirty pages (nrpages=2)`. A reboot cleared it. It was the first time in many boots that day.

Cause: `setup_loop()` attached the backing file with `LOOP_SET_FD`, then set offset and size with `LOOP_SET_STATUS64`. In between, udev or udisks probe the new device at the backing file's full size (udisksd held one of the test devices open afterwards). Kernel 5.4's `loop_set_status()` refuses the offset change with EAGAIN while the device still has cached pages.

First attempt, retrying `LOOP_SET_STATUS64` on EAGAIN: rejected. A test that keeps reading the device during setup reproduced the EAGAIN, and one retry then sat in `blk_freeze_queue` for a few minutes before it returned.

Fix: `rootfs/patches/droidian-apex-manager/0001-…` uses `LOOP_CONFIGURE`, which attaches and configures in one call. The kernel has it backported (`include/uapi/linux/loop.h`, ioctl 0x4C0A). The two-step setup with an EAGAIN retry stays as the fallback for kernels without it. Tests:
- The same race test: 20 of 20 setups succeeded, no new "dirty pages" warnings, no stall, no leftover loop devices.
- Reboot at 20:33 with the +stone1 package: all 10 APEXs mounted, no warnings.

## 6. 5G limited to NSA

Item 4 found the modem trying 5G standalone (SA), Fizz rejecting it (5GMM cause #27, "N1 mode not allowed"), and IMS dropping each time. Android limits such carriers to NSA through Qualcomm's QtiRadio HAL. This vendor has no AIDL radio HAL, so Android 14's `setN1ModeEnabled` isn't available.

**The interface.** HIDL `vendor.qti.hardware.radio.qtiradio@2.6::IQtiRadio/slot1` and `/slot2`, served by qcril (`qcrilNrd`). The method list and transaction codes come from the vendor's own proxy libraries (`/vendor/lib64/vendor.qti.hardware.radio.qtiradio@*.so`, with `nm` and `objdump`):

| Call | Code | Arguments |
|---|---|---|
| `setCallback` (1.0) | 1 | response, indication binders |
| `setNrConfig` (2.5) | 20, oneway | serial, config |
| `queryNrConfig` (2.5) | 21, oneway | serial |
| `setNrConfigResponse` (2.5 response) | 17 | serial, error, status |
| `onNrConfigResponse` (2.5 response) | 18 | serial, error, config |

qcril (`libqcrilNr.so`, `qcril_qmi_nas_request_set_nr_config`) passes the value unchanged to the modem's QMI NAS "NR5G disable mode": 0 = disable nothing (combined SA+NSA), 1 = disable SA (NSA only), 2 = disable NSA (SA only). With `persist.vendor.radio.adb_log_on=1` (back to 0 now), qcril logs to logcat's radio buffer.

The modem was on 0. After setting 1, qcril logged `qmi_client_error 0`, and the next query read 1. The modem keeps the value across reboots: it read back 1 right after a reboot.

**Tests:**
- WWAN off/on, the test that produced six `registrationFailed` in 15 s on mode 0: none this time, and IMS registered again.
- Reboot at 21:19: 490 LTE, IMS registered within 25 s, no `registrationFailed`.
- NSA itself could not be observed in use. On 610 (Bell roaming) the modem reports `endc_available: 1, restrict_dcnr: 1`, so the network restricts dual connectivity there.

**Boot service.** `stone-nr-mode.service` runs `/usr/lib/stone/nr-mode.py nsa slot1 120` (python3-gbinder, user `radio`) after ofono. It queries, sets only if the value differs, and queries again. For a carrier that allows SA, override `ExecStart` with `combined`.

Quirks found on the way:
- The callback object must declare a short interface chain (`@2.5`, `@1.0`). With all of 1.0 to 2.6 declared, the 2.0 replies arrived but the 2.5 ones never did.
- python3-gbinder aborts at interpreter exit ("unaligned tcache chunk detected"), so the script exits with `os._exit()`.
- Registering a callback on `IQtiRadio/slot2` gets qcril's second instance killed by seccomp (init: `vendor.qcrild2` "received signal 31", SIGSYS), and init restarts it. That is also what made a second slot in the same process crash or hang. So the service handles slot 1 only. Slot 2 is on NSA too: it was set on the first test run.


## 7. Bluetooth

**Not starting at all:** `bluebinder` failed with "No such device": no `/dev/vhci`, because nothing loaded `hci_vhci.ko` (built with kernel `#21`, in `/lib/modules/stone/`). `stone-vhci.service` (from the carryover, ordered before bluebinder) loads it. Then bluebinder came up, BlueZ saw the controller, and PulseAudio's Bluetooth modules registered A2DP source and sink. BlueZ also lists the hands-free gateway.

**Fixed address:** `stone-bt-address.service` and `/usr/lib/stone/bt-address.sh`, adapted from stone-ut. stone-ut saw the HAL sometimes take the byte-reversed address, which made pairings look forgotten. Instead of stone-ut's `setprop` loop through `lxc-attach`, the vendor init overlay (`droid-vendor-overlay/etc/init/stone-bt-bdaddr.rc`) sets `ro.vendor.bt.bdaddr_path` at `post-fs-data`. The script writes `/android/data/vendor/bluetooth/bdaddr` before bluebinder starts. The canonical address is the one the HAL used and BlueZ stores its pairings under (not recorded here). After a reboot, the controller showed it.

**First start failing at boot:** the HAL logged `InitTransport: unable to open /dev/ttyHS0: Permission denied(13)`, died, and bluebinder spun ("Remote has died, trying to reconnect", 54 s of CPU) until systemd's start timeout. The restart worked. Cause: Android's ueventd resets ttyHS0 when the container starts, and the vendor's `init.qcom.rc` gives it back (`chown bluetooth net_bt`) only in its boot actions, after the HAL is started. bluebinder turned Bluetooth on in between. Afterwards host udev also reset the node to Debian's root:dialout. Fixes:
- `/usr/lib/stone/wait-bt-uart.sh`, run from `bluebinder.service.d/zz-stone.conf` after Droidian's `waitforservice`, waits until ttyHS0 belongs to uid 1002. It must not redirect to `/dev/null`: the unit's `DevicePolicy=strict` refuses to open it.
- `71-stone-bluetooth.rules` keeps ttyHS0 at 1002:3002 0660 on the host side.
- `TimeoutStopSec=10`: bluebinder ignores SIGTERM while it retries a dead HAL.

Boot at 22:02: bluebinder started in 5 s, the adapter powered, no permission error.

**The Bluetooth switch (open).** `rfkill block bluetooth` blocks both Bluetooth rfkill switches, `hci0` and `bt_power`, and the latter cuts the chip's power. Phosh's switch does the same through gsd-rfkill (`BluetoothAirplaneMode`). In one test (21:49), the HAL's orderly close then sent an HCI Reset to the unpowered chip ("HCI Reset Cmd CC Not Rcvd", SSR), and the HAL died and was restarted by init. After the unblock, bluebinder did not recover by itself and needed a restart. stone-ut saw the HAL survive two toggles on UT. giuliac-ut's fix makes `/dev/rfkill` root-only, which would break Phosh's switch. Its `bt-power-watch.py`, which restarts bluebinder after a `bt_power` unblock, would fit. Also: systemd-rfkill restores a blocked `bt_power` at boot. Needs a test of Phosh's switch with the screen on: with the screen off, mobile-power-saver freezes gsd-rfkill.

**bluebinder at 100% of a core after Bluetooth power saving (2026-12-16, fixed).**
- **Seen:** bluebinder in a restart loop all morning (over 100 restarts), each start spinning at 100% of a core until systemd's 90 s start timeout. It began when mobile-power-saver turned Bluetooth power saving on at screen off. The HAL logged `InitTransport: unable to open /dev/ttyHS0: Permission denied(13)`, killed itself ("Killing daemon to recover as controller init failed"), and init restarted it, over and over.
- **Cause:** in the Halium container `/dev/ttyHS0` belonged to `root:net_bt`. The HAL runs as `bluetooth` and is not in `net_bt` (its groups are 1000, 2901, 3004, 3010). `init.qcom.rc` gives the node to `bluetooth` once, at boot, and no `ueventd.rc` rule names it. Any later "add" uevent for it makes the Halium `ueventd` reset the owner to root (group and mode stay).
- **The source of those uevents:** Andromeda's Android cold-boots its `ueventd` at every start, about 2,400 synthetic "add" uevents (`SYNTH_UUID=0`) for every device on the phone. The node's change time matched the Android starts to the second. `udevadm trigger` does the same.
- **Why it waited for power saving:** the HAL keeps the port open, so nothing showed until Bluetooth was next turned on, which power saving does at screen on.
- **Fixes:**
  - `boot/vendor-fixups.py` writes the vendor's `ueventd.rc` with `/dev/ttyHS0 0660 bluetooth net_bt` appended into the vendor overlay, pinned to the vendor file's SHA256. It ships in the boot image, so a fresh install needs `boot/build.sh` rebuilt. On the test phone the overlay file was written by running the new script once.
  - bluebinder +stone1 (`rootfs/patches/bluebinder`) no longer spins when the HAL does not come up. Both loops were bluebinder's own: a watched `/dev/vhci` with a full buffer, and `check_bt_state()` as an idle source. Before: 998 ticks of CPU in 10 s with a failing HAL; after: 5. A normal start still takes 3 s.
  - Skipping Andromeda's cold boot instead (`ro.cold_boot_done=true`) does not work: Android's `apexd-bootstrap` needs the loop devices it creates, and failed.
- **Checked after a reboot:**
  - Android started (its cold boot touched `ttyHS0` again), and the node stayed `bluetooth:net_bt`;
  - a bluebinder restart (HAL close and initialize) gave "Bluetooth initialized successfully" and a powered adapter;
  - BlueZ power off and on works.
  - `/dev/goodix_fp` and `/dev/lirc0`, also reset to root by the cold boot, are 0666, so the fingerprint and IR HALs keep working.
- **Still open:** the cold boot also makes host udev re-run its rules for every device at each Android start.

**Kernel panic in BFQ (2026-12-16, mitigated).** The phone rebooted by itself. ramoops showed a panic in `rb_next` ← `bfq_bfqq_served` during an `fdatasync`, while Andromeda's Android started. The vendor's `init.qti.kernel.rc` sets BFQ on every UFS LUN, and this kernel's BFQ (5.4, `CONFIG_BFQ_GROUP_IOSCHED`) has known use-after-free bugs in its group handling. `boot/vendor-fixups.py` switches those lines to `mq-deadline` (needs the boot image rebuilt); the test phone was switched by hand. Details in `docs/android-apps.md`. The rfkill case above (`bt_power` cutting the chip) is not tested again.

**User test (2026-12-13), Moondrop earbuds.** Music plays. Three problems:
1. Music quiet: about 75% of the slider for the loudness Android and UT gave at 25%.
2. Calls ignore the headset: only earpiece and speaker. After the call, the default output stayed on the speaker.
3. The headset's volume jumps to maximum whenever it connects. Reconnecting after the earbuds come out of the case works. After Bluetooth is switched off and on in Phosh it doesn't, though a manual connect is quick. So Phosh's switch did not break Bluetooth in this test.

Causes and changes (deployed; not yet tested with the earbuds):
- **Volume (1, 3).** Droidian's PulseAudio is 14.2, without AVRCP absolute volume (added in 15). Phosh's slider attenuates the A2DP sink in software, on top of the earbuds' own stored volume. `stone.pa` loaded no `module-device-restore`, so each connect started the sink at 100%. Changes:
  - `stone.pa` loads `module-device-restore restore_port=false`.
  - `bt-volume.py` (user unit `stone-bt-volume.service`) sets BlueZ's `MediaTransport1.Volume` to 127 when an A2DP transport appears. BlueZ sends that to the earbuds as AVRCP SetAbsoluteVolume, so the slider becomes the only volume. stone-ut's commit 8d87991 did the same through PulseAudio's absolute-volume sink.
- **Calls (2).** callaudiod knows only earpiece and speaker. On Ubuntu Touch, telephony-service selected the UCM `Bluetooth` port (voice over SLIMBUS_7), and PulseAudio's "SCO over PCM" patch opened SCO while `source.fake.sco` was in use. Droidian's PulseAudio has no such patch. `call-audio-router.py` now:
  - during a call, turns the earpiece route into the headset when a Bluetooth card offers `headset_head_unit`: it sets that profile (served by ofono's `hfp_ag_bluez5`) and the `[Out] Bluetooth` / `[In] BluetoothMic` ports;
  - keeps SCO up by recording from the headset's hands-free source, so PulseAudio acquires the transport and ofono connects SCO;
  - after the call, puts the card back on its previous profile, and gives the default sink back to the Bluetooth sink that had it before the call, moving streams along.
  
  Calls are narrowband (CVSD): PulseAudio 14's ofono agent offers no mSBC. Droidian's ofono has no `org.nemomobile.ofono.bluetooth.CallVolume`, so `call_volume.py` can't set the headset's call volume. (Corrected in item 20: it has it while a headset is connected, and it works.)
- **Reconnect (3, case 2).** `stone-bt-autoconnect.service` and `bt-autoconnect.py` from the carryover. On power-on, they connect the devices that were connected at power-off, or else the last one used: paired, trusted devices with an audio profile.

**Second user test (2026-12-13).**
1. Music still needed about 70% on the slider. `bt-volume.py` had done nothing: it matched the transport's UUID against A2DP Sink (110b), but a transport carries the local endpoint's UUID, A2DP Source (110a). The earbuds' own volume was 40/127. Fixed. After a restart it logged "A2DP headset volume: 40 -> 127". Volume restore on reconnect works.
2. The call went to the headset at first. Speaker and back worked once; the second time the call stayed on the earpiece, and the next call never used the headset.
3. Reconnect works in both cases, with the volume remembered.

**Calls losing the headset.** After that, PulseAudio refused the hands-free profile ("Refused to switch profile to headset_head_unit: Not connected", `available: no`), though ofono still had the card. With PulseAudio's debug log: "HF card removed" came from PulseAudio, right after "Device /org/bluez/hci0/dev_… removed" for another device. Those are temporary devices found by discovery, expiring. Discovery ran the whole time because gnome-control-center was open on its Bluetooth panel.

btmon showed the hands-free RFCOMM channel to the earbuds staying up. bluetoothd meanwhile logged "Unable to create object for found device" for the earbuds' own address.

Cause: PulseAudio 14.2's `backend-ofono.c` `device_unlink_cb()` drops a hands-free card whenever any device is unlinked. Upstream fixed it in 16: b1057f1a, "bluetooth: Only remove cards belonging to the device." (Jolla; Ubuntu Touch's Sailfish-derived PulseAudio likely had it). Backported as pulseaudio +stone1 (`rootfs/patches/pulseaudio/`). Droidian's tree doesn't apply `debian/patches` at build time, so the change is in the source itself. The first build lacked it for that reason.

After installing the patched module (23:53), the hands-free profile stayed available for 90 s after a reconnect, with discovery running. A deterministic test (removing a discovered stranger device) wasn't possible at the time, since no other devices were in range. The user's next call test is the real check.

**Third user test (2026-12-14):** music volume normal; calls stay on the earbuds across speaker on/off and mute on/off. Bluetooth audio (A2DP, HFP calls over SLIMbus, volume, reconnect) works.

Open for Bluetooth:
- Calls are narrowband (CVSD): PulseAudio 14's ofono agent offers no mSBC.
- The call volume slider doesn't reach the headset (no `org.nemomobile.ofono.bluetooth.CallVolume` in Droidian's ofono); the earbuds' buttons do. **Corrected in item 20:** the interface exists while a headset is connected, and the volume keys set the headset's gain during calls.
- The first-ever connection of a new headset starts at 100% (`module-device-restore` has nothing stored yet).
- Not yet in the image: the +stone1 packages (`rootfs/build.sh` still installs Droidian's builds).

## 8. GNSS

**What Droidian brings.** geoclue 2.7.1+droidian1 with its `[hybris]` source enabled in `/etc/geoclue/geoclue.conf`. It talks to `android.hardware.gnss@1.0::IGnss/default` over gbinder (served by the vendor's `android.hardware.gnss@2.1-service-qti`), including AGnss, AGnssRil and XTRA. It never calls `IAGnssRil::updateNetworkState`, though.

**From the carryover (stone-ut):**
- `stone-gnss-netstate.service` with `gnss-netstate.py`: sets `persist.sys.xtra-daemon.enabled=true`, so `loc_launcher` starts `xtra-daemon`, and reports NetworkManager's state to the HAL. Without it, `xtra-daemon` doesn't run, and the engine gets no time or orbit assistance.
- `stone-gnss-cacert.service` with `gnss-cacert.py`: stands in for the vendor's CACertService.apk (`vendor.qti.hardware.cacert@1.0::IService`), which XTRA's HTTPS download needs.

Both run as `radio`, ordered after `lxc@android.service` instead of UT's `lxc-android-config.service`.

**mobile-power-saver** froze geoclue (and polkit, nfcd and others) with the screen off, so geoclue didn't answer clients. `geoclue.service` and both GNSS helpers are now in the stone override's `suspend-system-services-blacklist`. An app tracking location with the screen off needs geoclue awake. The CA stand-in must answer whenever `xtra-daemon` downloads. The running mps reads the list only when it starts.

**Indoor checks (2026-12-14):**
- A geoclue client must run as a user with an agent (`droidian`, Phosh). As root, `GetClient` gets no answer.
- With desktop ID `gnome-datetime-panel` (allowed without the agent): Wi-Fi location (geoclue's "ipf fallback", 25 km) within 4 s.
- The session made `xtra-daemon` fetch NTP time and inject it into the engine (uncertainty 89 ms).
- No XTRA download this time, probably because the modem's orbit data is still valid.
- No satellite fix indoors, as expected.

Location Services (`org.gnome.system.location enabled`) was off for the user.

Open: an outdoor fix (the user, in GNOME Maps, with Location Services on).

## 9. The ext-qti UI-ready message (qcrilhook)

Item 3's ext-qti patch (UBports `ba005f3d`) sends qcril `QCRIL_EVT_HOOK_SET_ATEL_UI_STATUS`. Until it arrives, qcril holds USSD replies and incoming SMS in its "power opt" buffers. At ofono start the patch logged "`vendor.qti.hardware.radio.qcrilhook.IQtiOemHook/oemhook0` not available", and it never sent the message.

It was not timing. The patch looks only for the AIDL `IQtiOemHook` on `/dev/binder`, and this vendor registers only the HIDL `vendor.qti.hardware.radio.qcrilhook@1.0::IQtiOemHook/oemhook0` (and `oemhook1`) on `/dev/hwbinder`; `binder-list` on `/dev/binder` has no qcrilhook at all. The HIDL entry in the listing had looked like the service registering later.

The vendor's proxy (`vendor.qti.hardware.radio.qcrilhook@1.0.so`) gives the same layout as the AIDL interface:
- `setCallback(response, indication)` = 1;
- `oemHookRawRequest(int32 serial, vec<uint8>)` = 2, oneway (flags 1);
- response and indication callbacks = 1.

Fix: `rootfs/patches/ofono-binder-plugin-ext-qti/0002-…`, ext-qti +stone2. It watches both variants, each with its registration and death handlers, and sends `setCallback` plus the UI status to whichever is registered, again when it reappears.

Result (2026-12-14):
- ofono: "Connected to vendor.qti.hardware.radio.qcrilhook@1.0::IQtiOemHook/oemhook0", `setCallback` status 0, "ATeL UI status 1, status 0", at boot and after an ofono restart.
- qcril (logcat radio buffer, `persist.vendor.radio.adb_log_on=1`, back to 0 now): `OemHookImpl::oemHookRawRequest serial=1 length=17`, then `qcril_qmi_nas_oem_hook_set_atel_ui_status_to_modem`, "updated ATEL UI READY REQ to cache 1".
- After the ofono restart, qcril first logged "Client died. Cleaning up callbacks" for the old instance, then took the new `setCallback`.

Untested: a USSD code and an incoming SMS while the phone is idle.


## 10. MMS

Chatty uses mmsd-tng 2.6.3 (user service), which talks to ModemManager, here ofono2mm. The user: SMS fine, MMS neither received nor sent.

**Settings.** mmsd-tng found no entry for operator 302500 with APN `mobile.bm` in mobile-broadband-provider-info, so it kept placeholders (`http://mms.invalid`, `apn.invalid`). Fizz's values, from stone-ut: APN `mobile.bm` (the internet APN), MMSC `http://mms.mobile.bm`, proxy `mmsproxy.mobile.bm:80`. They're written to `~/.mms/modemmanager/mms`. They are per user; Chatty's SMS and MMS settings set the same three values. ofono's own `mms` context (`media.videotron`, from apndb) is not used by mmsd-tng.

**Receiving.** ofono hands WAP push (port 2948) only to a registered `org.ofono.PushNotificationAgent`, never to `MessageManager.IncomingMessage`. mmsd-tng expects ModemManager to expose the push as a received SMS whose `Data` holds it, with no `Text`. ofono2mm registered no agent, and its SMS objects had no `Data` property. Fix: `rootfs/patches/ofono2mm/0002-…`, ofono2mm +stone2. It logs "Registered as ofono PushNotification agent", and each push becomes such an SMS; mmsd-tng processes and deletes it.

**Wi-Fi up.** mmsd-tng logged "Binding resolver queries to interface rmnet_dataN", then "Timeout while contacting DNS servers", "Failed to resolve proxy". As a user it can't bind to an interface (CAP_NET_RAW), so its queries to the carrier's private DNS servers followed the default route over `wlan0`. Fix: `stone-mms-route.service` with `mms-route.py`, adapted from stone-ut's (which read ofono contexts for nuntium). It takes the connected ModemManager bearer on `MMS_APN` (interface, gateway, DNS) and the hosts from each user's mmsd-tng settings. It adds /32 routes over the bearer's interface for the DNS servers and the resolved proxy and MMSC addresses, follows bearer, NetworkManager and settings changes, and checks every 15 s that the routes are still there. Result with Wi-Fi up: routes over `rmnet_data3`; as the user, the proxy's port 80 is reached from the mobile address.

**Screen off.** `mmsd-tng.service` (user) and `stone-mms-route.service` were added to the mobile-power-saver blacklists, so an MMS arriving with the screen off is fetched then.

**User tests (2026-12-14):** receiving and sending work with Wi-Fi off, and with Wi-Fi on after the route fix.

Open: Fizz's MMS settings are per user (Chatty's SMS and MMS settings, or `~/.mms/modemmanager/mms`); mobile-broadband-provider-info has no Fizz entry.

## Remaining hardware (extension, 2026-12-14)

After items 1–10, the user listed what still doesn't work or is untested: camera, sensors (rotation, brightness, proximity), hardware decoders, fingerprint, the IR emitter, NFC (to be hidden; this SKU has none), and more. This extension takes stone-ut's hardware work item by item.

For each item it gives:
- what stone-ut found and fixed (its document and item in parentheses);
- what Droidian uses instead of Ubuntu Touch's component;
- what a survey of the phone showed on 2026-12-14;
- the planned steps.

The rules stay the same: live first, then the overlay or a +stone package.

**Fix order** (most used first; items that block others come earlier):
1. Sensors (item 11): rotation, automatic brightness and proximity in calls all depend on them, and so does photo orientation.
2. Camera (item 12), then the flashlight check (item 13).
3. Fingerprint (item 14).
4. Hardware video decoding (item 15).
5. Power: suspend and standby drain, battery readings (item 16).
6. USB: MTP next to the ssh network gadget (item 17).
7. Smaller items: microSD (18), the duplicate Wi-Fi list (19), LE keyboards (20), NFC hidden (21), the IR emitter (22), vibration (23).
8. Display: 120/60 Hz, the cutout, GPU APIs (item 24).
9. Checks with no known problem: second SIM, hotspot, flight mode, offline charging, clock across reboots (item 25).

## 11. Sensors: rotation, light, proximity, compass

**stone-ut** (`roadmap-hardware-2.md` item 1):
- The vendor's HAL is the AIDL `android.hardware.sensors-service.xiaomi-multihal`, `android.hardware.sensors.ISensors/default` on `/dev/binder`.
- UBports' sensorfw 0.15 talks to it through gbinder, which needs libgbinder's `aidl3` protocol (`ApiLevel = 34`).
- Sensors found: `icm4x6xx` (accelerometer, gyroscope), `qmc630x` (magnetometer), `tmd2755` (light, proximity), fused sensors, `Device Orientation` (type 27).
- On top: repowerd for proximity in calls and automatic brightness, ordered after sensorfwd, with a brightness curve generated from the vendor overlay.

**Droidian:**
- sensorfw 0.14.8 (`sensorfw-qt6`, `libsensorfw-qt*-hybris`: the hybris adaptors, through Android's sensor service, not gbinder).
- `hadess-sensorfw-proxy` stands in for iio-sensor-proxy's D-Bus API, which phosh (rotation, automatic brightness) and Calls (proximity) use.
- Our image already sets `aidl3` for every gbinder client (`/etc/gbinder.d/90-stone-aidl3.conf`).

**Survey:**
- `sensorfwd` active, but rotation doesn't work (user).
- `iio-sensor-proxy.service` failed; it's enabled although the hadess proxy replaces it.
- The vendor HAL and Halium's `sensorservice` are registered.

**Steps:**
1. See what sensorfwd's hybris adaptors find (journal, `sensord` debug), and whether readings reach the hadess proxy (`monitor-sensor`).
2. If the hybris path finds nothing: either Halium's `sensorservice` doesn't serve the vendor HAL, or the adaptors need the AIDL route. Then compare sensorfw 0.15's gbinder adaptors (stone-ut used them).
3. Mask or disable `iio-sensor-proxy` if the hadess proxy owns its name.
4. User checks: rotation; automatic brightness (phosh's setting, and the curve); the screen off at the ear in a call; the compass against a real one.

**Found (2026-12-14):**
- Droidian's `libsensorfw-qt6-hybris` 0.14.8 is a gbinder backend that knows only the HIDL `android.hardware.sensors@1.0/2.0/2.1::ISensors/default` on `/dev/hwbinder` (its strings). This vendor has only the AIDL HAL, so sensorfwd started but reached no sensor.
- `iio-sensor-proxy.service` is really `hadess-sensorfw-proxy` (its drop-in `10-hadess-sensorfw-proxy.conf`, `BindsTo=sensorfwd`). It provides `net.hadess.SensorProxy` for phosh. At boot every `load_plugin` failed, then the proxy segfaulted: that was the failed unit.

**Fix:** sensorfw 0.15.3 (`rootfs/patches/sensorfw/`, +stone1). Upstream added AIDL to the binder backend in 0.15.2 (`b815e0d`); Droidian's fork stops at 0.14.8. The package is Droidian's packaging and source changes re-applied to upstream 0.15.3. Our image already sets `aidl3` for gbinder (`90-stone-aidl3.conf`). Installing it needs the qt5 compatibility packages upgraded first (the qt6 ones declare `Breaks` on the old qt5).

**Result** (`monitor-sensor`, after a reboot too): accelerometer (orientation), ambient light (about 110 lux in the room), proximity (near 0), and a compass heading that updates. The proxy is active and owns `net.hadess.SensorProxy`. One "failed to call request_sensor" early in boot did no harm.

## 12. Camera

**stone-ut** (`roadmap-hardware.md` item 7). Everything was in the vendor stack, not in the app:
- Kernel patch 0005: all sensors and the flash share TLMM pin 38. It's in kernel `#21`, which this image uses.
- CamX `camxoverridesettings.txt` with `MultiCameraEnable=FALSE`, and `persist.vendor.camera.mapid=0`. Otherwise camera 0 is Xiaomi's logical wide + depth bokeh camera, whose AlgoControl node aborts the provider.
- Video recording: the Halium `libaudioclient.so` waited forever for an AudioFlinger in `releaseAudioSessionId()`. stone-ut patched it to return at once.
- Sensors on this unit: OV48B rear (slot 0), OV08D10 front (slot 2), SC202CS mono depth (slot 1).

**Droidian:** droidian-camera (the app) on gstreamer1.0-droid's `droidcamsrc`, through libdroidmedia and the container's camera service (`media.camera`), on the vendor's `android.hardware.camera.provider@2.4::ICameraProvider/legacy/0`.

**Steps:**
1. Open the camera and read the journal, logcat and tombstones. Expect the provider abort from the bokeh pipeline.
2. Apply the CamX setting and the property: the setting by overlaying the vendor file through `/usr/lib/droid-vendor-overlay`, the property in an init `.rc` there, as for Bluetooth.
3. Recording: check whether gst-droid's path reaches `releaseAudioSessionId()`; if so, carry stone-ut's library patch.
4. User checks: preview and photos on both cameras, switching, video with sound, flash, tap to focus, zoom, photo orientation (needs item 11).

**Found (2026-12-14):**
- stone-ut's three fixes are already in place: kernel patch 0005 is in `#21`; this phone's vendor has `MultiCameraEnable=FALSE` in `camxoverridesettings.txt`; and `persist.vendor.camera.mapid` is `0`.
- Headless test, `droidcamsrc` to `fakesink` from Python as the user: rear camera 133 frames in 8 s, front 194, no provider crash. It needs the session's environment: `HYBRIS_LD_LIBRARY_PATH` with `/system/lib64` first (stage 4) and `LD_PRELOAD=libtls-padding.so`. Without them the plugin doesn't load (the vendor `libbinder` has no `PermissionCache`, and libhybris' TLS check fails).
- User: all five checks pass (preview and photos on both cameras, switching, video with sound at 30 fps, flash, tap to focus and zoom, photo orientation).
- droidian-camera uses the `aal` backend: QtMultimedia with `qt5-cameraplugin-aal` for the viewfinder and photos. Its recording pipeline (`main.qml`) encodes video with `jpegenc`, Motion-JPEG in Matroska, in software; 36 MB for a short clip. Audio is AAC through `droidaenc`. Hardware H.264 (`droidvenc`) belongs to item 15.

**Viewfinder after rotating** (user): with autorotation on, landscape and back left the viewfinder 90° clockwise until the app restarted; photos were fine.
- `VideoOutput`'s `autoOrientation` uses QtMultimedia's `QVideoOutputOrientationHandler`: `(360 - angleBetween(nativeOrientation, orientation)) % 360`, plus the sensor's mounting.
- Qt Wayland (`QWaylandScreen`) has no `nativeOrientation`, so Qt uses the primary orientation, which follows the rotated geometry. That arrives after the orientation signal. On the way back to portrait the handler still saw a landscape primary orientation and computed 90°, and nothing recomputed it.
- `qt5-cameraplugin-aal`'s `RotationHandler` only sets the photos' rotation, from the orientation sensor.
- Fix: `rootfs/patches/droidian-camera/0001-…`, droidian-camera +stone1. It computes the same angle in QML with the panel's portrait as the native orientation, and sets `Screen.orientationUpdateMask` for all four orientations (autoOrientation used to). Fixing `QWaylandScreen::nativeOrientation` in Qt Wayland would cover every Qt app, but means rebuilding Qt.

**Seen on the way:** Android's `android.hardware.cas` service (in an APEX; unused here) aborts every 5 s ("Error while registering cas service: -3"), filling the tombstones. To be turned off.

## 13. Flashlight

**stone-ut** (`roadmap-hardware-2.md` item 5): there is no LED class device. The torch runs only through the camera HAL, `ICameraDevice@3.2::setTorchMode()` on the HIDL provider, so `stone-torch.service` bridged the indicator's file backend to it.

**Droidian:** `flashlightd`. The user reported the flashlight working in stage 4.

**Step:** check that it still works now that the camera is used, and while the camera app is open (the HAL refuses with `CAMERA_IN_USE`).

**Result (2026-12-14):** the user checked it: the flashlight works. Nothing to change.

## 14. Fingerprint

**stone-ut** (`roadmap-hardware-2.md` item 8):
- The vendor side was fine: `android.hardware.biometrics.fingerprint@2.3-service.xiaomi`, with gatekeeper for the enrolment token.
- Ubuntu Touch's biometryd crashed on an Ubuntu-only D-Bus call. Fixed with biometryd main plus a patch (direct gbinder to the HAL).

**Droidian:** `droidian-fpd` (gbinder) and `fpd-unlock`.

**Survey:** droidian-fpd runs, the HAL is registered, and mobile-power-saver freezes droidian-fpd with the screen off.

**Steps:**
1. Enrol a finger, with Droidian's tool or Settings.
2. Unlock from the lock screen, with the screen on and then off. The sensor is in the power key, so screen-off unlock probably needs fpd awake: consider the mps blacklist.
3. The templates' location, and whether they survive a reboot.

**Found (2026-12-14):**
- Enrolment in Settings > Fingerprint works (sensor FPC1542, about 26 touches). Screen-on unlock works, and a wrong finger is refused (user).
- Screen-off unlock did nothing: the user had to press the power key first, then touch the sensor. Two causes:
  - `fpd-unlockd` identifies only while logind's `IdleHint` is false. It calls `Abort` when the session goes idle and `Identify` when it stops being idle, so nothing listened until the power key woke the display (the journal shows every `Identify` 1–3 s after a power press).
  - mobile-power-saver freezes `droidian-fpd` and `fpd-unlockd` 30 s after the screen goes off (`cgroup.freeze` 1 for both).
- The phone never suspends (`/sys/power/suspend_stats/success` 0, autosleep off) and the FPC interrupt (`msmgpio 17`, `soc:fpc1020`) is armed, so the kernel side needs nothing.
- `UnlockSession()` on a blank session unlocks it but leaves the display off (DRM `card0-DSI-1/dpms` stays `Off`). Setting `org.gnome.Mutter.DisplayConfig` `PowerSaveMode` to 0 afterwards turns it on, and Phosh resets the idle state itself, so it stays on.
- `droidian-fpd` ends an identification after 30 s (`m_cancelTimer`, emits `Failed`), and refuses `Identify` while busy.

**Fix:**
- fpd-unlock +stone1 (`rootfs/patches/fpd-unlock/0001-…`):
  - `fpd-unlockd` identifies whenever the session is locked, display on or off.
  - It starts again 1 s after each 30 s timeout, waits longer while attempts fail at once (up to 60 s), and waits 30 s after `ERROR_LOCKOUT`.
  - After a match it unlocks, then sets `PowerSaveMode` 0 if the display is off.
  - It acts on `Identified` only while its own `Identify()` runs (upstream unlocked on any client's match), and starts again when `droidian-fpd` restarts.
- `droidian-fpd.service` and `fpd-unlockd.service` added to mobile-power-saver's blacklists (`20_stone_mobile_power_saver.gschema.override`).
- Changing the blacklist on a running phone leaves services frozen by the old list frozen: thaw them by hand, or reboot.

**Result:**
- Locked with the screen off, the helper starts a new identification every 31 s and neither process is frozen.
- User, all four checks pass: a touch on the power key unlocks from a blank screen and turns it on; pressing the key with the finger works too; a wrong finger is refused and the screen stays off; the same after a reboot.

**Templates:**
- `droidian-fpd` registers as Android user 100000, so the vendor HAL keeps the template in `/android/data/vendor_de/100000/fpdata/user.db`.
- `droidian-fpd`'s finger names are in `/var/lib/droidian-fpd/100000`.
- Both are on persistent storage, and the finger was recognised right after a reboot.
- `/android/data/vendor_de/0/fpdata` gets only the HAL's 5-byte `fpc1542_*_enum_tpl_*.fmi` logs, one per HAL start.

**Limits:**
- Like Android phones with a power-key sensor, the sensor is live in a pocket. Five wrong touches lock it out for 30 s.
- The proximity sensor doesn't block it yet.

## 15. Hardware video decoding

**stone-ut** (`roadmap-hardware-2.md` item 3): it already worked. Qualcomm's Codec2 decoders (`c2.qti.avc/hevc/vp9.decoder`, service `media.hwcodec`) through gst-hybris' `amcviddec`. Browser video stayed software-decoded.

**Droidian:** `gstreamer1.0-droid` (`droidvdec`/`droideglsink`) through libdroidmedia.

**Steps:**
1. `gst-inspect` the droid elements, then decode a test file with `droidvdec` versus software, comparing frames per second and CPU (stone-ut's method).
2. Playback in the shipped video player and in the browser.
3. Camera recordings (item 12) playing back.

**Found (2026-12-14):**
- gst-droid's hardware elements: `droidvdec` (H.264 and VP9; no HEVC listed), `droidvenc` (H.264, from `DroidVideoMetaData` buffers), `droidaenc`/`droidadec` (AAC), and the sinks `droideglsink` and `droidvideotexturesink`. Ranks: `droidvdec` 257, just above `avdec_h264` 256.
- **Recording:** `droidcamsrc mode=2` with its `vidsrc` pad as `video/x-h264,width=1920,height=1080,framerate=30/1` (libdroidmedia's encoder, Android's), `h264parse`, plus AAC from `droidaenc`, into MP4. It starts with `droidcamsrc`'s `start-capture` action signal (`/tmp/rectest.py`).
  - Result: 6 s, 8.7 MB (about 12 Mbit/s), 162 frames (about 27 fps), H.264 baseline, AAC LC. The test process used 0.87 s of CPU in 6 s.
  - Without caps the camera picked 1920×864 at 10 fps.
  - `vidsrc` into `droidvenc` (metadata buffers) fails with a camera error at start.
  - The sinks of branches that carry nothing until capture starts need `async=false`. Otherwise the pipeline stays in PAUSED, the viewfinder sink holds its preroll buffer, the camera runs out of its ~10 buffers, and the camera service's drain times out when recording starts ("waitUntilDrainedLocked … Connection timed out"). A `queue` on the viewfinder branch starves it the same way.
  - Audio started before capture overflows ("Can't record audio fast enough"): gate it until the capture starts.
- **droidian-camera records Motion-JPEG in software** (item 12). Hardware H.264 through gst-droid needs the `start-capture` signal, which a QtMultimedia `gst-pipeline:` string can't send, and QtMultimedia gives no access to that pipeline. The app now records through the aal backend instead (below).
- **Decoding:** `droidvdec` creates the codec (`video/avc` 1920×1080) and reports colour `0x7f000789`, Android's opaque surface format. Frames stay in GPU buffers for `droideglsink`/`droidvideotexturesink`. Into a system-memory sink (`fakesink`) the allocation query fails and no frame comes out ("No valid frames decoded"). Software: `avdec_h264` decoded the 1080p clip at 222 fps (about 4 s of CPU, several cores); `openh264dec` at 75 fps.
- **Players:** Clapper (GTK sink) and the eog/Loupe image viewers; `gstreamer1.0-libav` is installed. `droidvdec` outranks `avdec_h264`, so whether Clapper plays H.264 through the hardware decoder, falls back to software, or fails needs a test: `~/Videos/hw-h264-test.mp4` (the hardware-encoded clip).

**Clapper crashed** on that file (user). `playbin` into an RGBA system-memory sink reproduces it (`/tmp/playtest.py`): it picks `droidvdec` (and `droidadec` for the audio); libdroidmedia logs `library "libI420colorconvert.so" not found` while trying to give normal frames, and the process segfaults (exit 139). With `droidvdec` demoted, `playbin` picks `avdec_h264` and plays; `droidadec` (AAC) works.
- First fix: `GST_PLUGIN_FEATURE_RANK=droidvdec:MARGINAL` for the user session (`etc/environment.d/61-stone-gst.conf`), so FFmpeg decoded in software. Superseded the same day by hardware decoding for players (below); the file is gone.

**Hardware recording in droidian-camera.** Not gst-droid: with `droidcamsrc`'s viewfinder in system memory (what a QML `VideoOutput` can draw), gst-droid refuses to record ("Cannot record video in raw mode"); its recording viewfinder is opaque Android buffers (`memory:DroidMediaQueueBuffer`, format `ENCODED`) for `droideglsink`. The aal backend (`qt5-cameraplugin-aal`, already the app's viewfinder and photos) has a full recorder, `AalMediaRecorderControl`: Android's MediaRecorder in the container's `camera_service` (Halium's `libmedia_compat_layer`), the hardware H.264 encoder, AAC from the app's PulseAudio capture through `/dev/socket/micshm`, MP4, and the rotation from QtSensors' orientation sensor. Ubuntu Touch's camera app records this way. Four things were in the way (QML test app `/tmp/aalrec.qml`, stacks with `lxc-attach -n android -- debuggerd -b`):
1. **`record()` froze the app for about a minute.** `MediaRecorderClient`'s constructor looks up `android.media.IMediaRecorderObserver` (registered by media-hub on Ubuntu Touch) and retries 10 times, about 5.5 s each. Fix: `stone-recorder-observer.service` (`usr/lib/stone/recorder-observer.py`, DynamicUser) registers one with libhybris' `android_media_recorder_observer_new()`. With it, recording starts in about 1 s.
2. **No sound, and the start hung:** the app's `AudioCapture` got "Permission denied" on `/dev/socket/micshm` (FIFO, `media:media` 0660, made by `camera_service.rc`'s `micshm.sh`). Fix: `setup-stone.sh` adds the user to `android_media` (1013); android-base's `adduser.conf` leaves it out.
3. **Releasing the recorder hangs `camera_service`**, as on stone-ut: the same Halium `libaudioclient.so` (SHA256 `97144b4e…`) waits forever for an AudioFlinger in `releaseAudioSessionId()`. Fix: stone-ut's `tools/patch-libaudioclient.py`, run at every boot by `usr/lib/stone/libaudioclient-overlay.sh` from an `android-mount.service` drop-in (`20-stone-libaudioclient.conf`), which bind-mounts the result (`5fe2f500…`) over `/var/lib/lxc/android/rootfs/system/lib64/libaudioclient.so` before the container starts (the same hook droidian-quirks uses for `libselinux_stubs.so`). `build.sh` copies the tool into the image. If the image's library ever differs, it is left alone.
4. **The hardware encoder vanished after a restart.** `vendor.qti.media.c2@1.0-service` is 32-bit, and 32-bit bionic aborts a process whose pid is above 65535 ("Limited by the size of pthread_mutex_t"). systemd's `50-pid-max.conf` sets `kernel.pid_max` to 4194304, and after 7 hours the container's pids were past 67000 (the `cas` service and `vendor.dataqti` restart every few seconds), so the codec service never came back once it restarted. Fix: `etc/sysctl.d/60-stone-pid-max.conf`, 32768 as on Android. This affects any 32-bit Android service that restarts late, not only the codecs.

droidian-camera +stone2 (`rootfs/patches/droidian-camera/0002-…`): the Camera's `captureMode` follows the photo/video switch, and the video button runs `camera.videoRecorder` instead of stopping the camera for a `gst-pipeline`. The backend resets its encoder settings to 1280×720 whenever the camera opens and keeps only sizes the camera lists, and QML passes on only changed values, so the size is cleared and set to 1920×1080 before each recording (with 30 fps and 7 bits per pixel, about 14.5 Mbit/s). MediaReview lists `.mp4` as well as the old `.mkv` and, with the thumbnail, applies the rotation stored in the file (`MediaPlayer.metaData.orientation`).

Result (test app, after a reboot with everything installed): `record()` about 1 s, `stop()` about 0.9 s, 6 s clip 10 MB, H.264 High 1920×1080 at 14.2 Mbit/s, AAC, rotation 90 in portrait. CPU while recording: camera provider 60–74 % of a core (the camera itself), `camera_service` 17 %, logd 7–9 % (Halium's libaudioclient logs every microphone read at verbose level), the app 7 %, the codec service 3 %.
- Frame rate: 30 fps in normal light, lower in dim light (17 fps with every gap 59 ms in a dim room). Android's API1 shim picks the fixed 30–30 range only when the recording hint is set as the frame rate changes, and the hint comes later, from `Camera2Client::startRecording`. libhybris' camera API has no range setter, so the aal path can't pin it. gst-droid pins 30–30 for its own recordings. Ubuntu Touch has the same behaviour (stone-ut's recording averaged just under 24 fps).
- `record()` and `stop()` are synchronous binder calls in the GUI thread, so the viewfinder pauses for about a second at each end.
- The encoder is the hardware one: at the start of a recording the kernel logs `msm_vidc … Opening video instance`, `camera_service`'s codec thread talks to `android.hardware.media.c2@1.0::IComponentStore/default` (Qualcomm's `vendor.qti.media.c2` service, not the `software` store in `media.swcodec`), and that service used 3 % of a core for 1080p30. A software encoder would need several cores.
- User (2026-12-14): all four checks pass (portrait and landscape clips, in-app review and Clapper upright with sound, front camera).
- Not fixed here: the first camera open after a boot aborts the camera provider. CamX calls `DisplayConfig::SetCameraLaunchStatus` on a handle to the display composer it took at its own start, but the composer is started and stopped several times during boot (`android-service@hwcomposer`, then phoc), so that handle is dead (`DEAD_OBJECT`). The provider restarts and later opens work.

**Hardware decoding for players** (Clapper showed `avdec_h264 [software]` after the demotion; the user: software decoding only is not shippable).
- *The kernel's own decoder, not usable.* `msm_vidc` exposes `/dev/video32` (`msm_vidc_vdec`: H.264, HEVC, VP9, MPEG-2 in; NV12 and UBWC out) and `/dev/video33` (`msm_vidc_venc`). GStreamer's `v4l2h264dec` skips them at probe time: the driver sets `CAPTURE_MPLANE|OUTPUT_MPLANE` but not `V4L2_CAP_VIDEO_M2M_MPLANE`, so GStreamer asks for single-plane formats only (seen with an `LD_PRELOAD` ioctl logger). Faking that bit registers `v4l2h264dec`, `v4l2h265dec`, `v4l2vp9dec`, `v4l2mpeg2dec`, `v4l2h264enc` and `v4l2h265enc`, but decoding fails further on, and the driver source (`techpack/video/msm/vidc`) shows why: it is Qualcomm's dialect for their Codec2 HAL, not the standard stateful API. `ENUM_FRAMESIZES` answers with zero bounds; there is no `TRY_FMT`, `S_SELECTION`, `CREATE_BUFS` or `EXPBUF`; `MMAP` is declared but has no allocator, and `USERPTR` is a front (`get_userptr` returns `0xdeadbeef`) for a dma-buf fd passed in each plane's `reserved[]`, along with the data offset and input tags; buffers must be 4K-aligned; events and controls are Qualcomm's. Making it standard means rewriting its buffer model in the driver Android's Codec2 also uses (and with it camera recording).
- *Codec2 through gst-droid, done.* `droidvdec` without hardware buffers gets Codec2's frames as bytes ("ByteBuffer mode"). gst-droid then converted them through Qualcomm's `libI420colorconvert.so`, which this vendor lacks: that was Clapper's crash. With the `dont-use-droid-convert` quirk it uses its own converters. Codec2 reports `OMX_COLOR_FormatYUV420SemiPlanar` (NV12), and the frames are linear: 1920×1080 is 3110400 bytes, chroma right after row 1080. gst-droid's converter assumed the chroma after 16-row padding (1088), so it read 16 rows too far down and up to 15 KB past the frame: a segfault on the camera clip (gdb: the `droidvdec0:src` thread in `libgstdroid.so`). gst-droid +stone1 (`rootfs/patches/gst-droid/`):
  1. Take the chroma offset from the frame size, and hand NV12 on as NV12 (plane copies, no I420 conversion).
  2. Hardware buffers only for a peer that names `memory:DroidMediaQueueBuffer`; the template-filtered caps query gave them to any peer that takes any memory (`fakesink` got opaque buffers).
  3. A `[decoder-caps]` group in `gstdroidcodec.conf` narrows a codec's caps.
  4. Wait at most 5 s for the codec's EOS when draining: libdroidmedia doesn't always pass a codec failure on, and the player hung at the end of the stream.
  5. (+stone2) Class `droidvdec`/`droidvenc` as `Codec/Decoder/Video/Hardware` and `Codec/Encoder/Video/Hardware`. Their class was `Decoder/Video/Device`; GStreamer recognises hardware codecs by `Hardware` in the class, and Clapper showed "droidvdec [Software]" (user) while it decoded in hardware.
- User (2026-12-14): Clapper uses `droidvdec` and plays the camera recordings smoothly.
- `etc/gst-droid/gstdroidcodec.conf` (new): the quirk for H.264; H.264 caps narrowed to what `c2.qti.avc.decoder` decodes (`/vendor/etc/media_codecs_holi.xml`: 96×96 to 1920×1088, width and height may swap; 8-bit profiles), so 4K or High 10 go to FFmpeg instead of failing; VP9 and HEVC off (Codec2 rejects gst-droid's VP9 buffers, "Bitstream has invalid crop", and HEVC's, "Unsupported input buffer"), so `vp9dec` and `avdec_h265` keep them; `droidadec` off (Android's software AAC decoder plus copies, 21 % of a core against 9 % for `avdec_aac`). gst-droid caches its caps in the GStreamer registry: after changing the file, delete `~/.cache/gstreamer-1.0/registry.aarch64.bin`.
- Results (`playbin` into a system-memory sink, real time; screen-on settings): the camera's 1080p clips, a portrait 1080×1920 clip and the hardware-encoded test clip use `droidvdec`; frames are bit-identical to `avdec_h264`'s (frame 20 compared plane by plane); a 4K H.264 clip goes to `avdec_h264`, VP9 to `vp9dec`. A 1080p camera clip costs 76–82 % of one core in total (player 49–54 %, Codec2 service 27 %, which copies the frames out of GPU memory in this mode) against about 140 % in software. First frame after about 0.95 s (software 0.35–0.65 s).
- Zero-copy (opaque buffers into the toolkit's GL) would need a GL upload for `memory:DroidMediaQueueBuffer` in GStreamer or GTK; not done.
- **Startup with the screen off took 9 s**, and that is not specific to video. Loading gst-droid on a non-main thread took 6.8 s against 1.3 s on the main thread, with the same 1.3 s of CPU: the thread slept in `__wait_rcu_gp` inside `openat`. In a multi-threaded process the kernel waits for an RCU grace period whenever the file table grows (`expand_fdtable` → `synchronize_rcu`). mobile-power-saver forces normal grace periods (`rcu_normal=1`, `rcu_expedited=0`) and, with the screen off, sets RCU's `jiffies_till_first_fqs`/`jiffies_till_next_fqs` to 1000 (the kernel clamps it to 250, 1 s at HZ=250), so each grace period took seconds. With the screen on (1 jiffy) the same load takes 0.18 s. Any multi-threaded program started with the screen off pays this; a follow-up for mobile-power-saver.

**Build accident (2026-12-14).** Installing gst-droid's build dependencies with `apt-get -y` pulled `libopencv-dev` through `libgstreamer-plugins-bad1.0-dev`, which brought the desktop Qt 5 and made apt remove Droidian's GLES Qt, droidian-camera, qt5-cameraplugin-aal, qtwayland5 and the droidian-phosh-full/droidian-extras metapackages. All 29 were reinstalled at the same versions in one transaction that removed the desktop Qt again (checked against `/var/log/apt/history.log`), and the 122 packages that install had added were autoremoved; `dpkg --audit` is clean. Simulate (`-s`) before installing anything on the phone.

## 16. Power: suspend, standby, battery

**stone-ut:**
- Suspend never happened at first: repowerd's libsuspend found no backend (`CONFIG_PM_WAKELOCKS=y`, no autosleep). Kernel `#21` added `CONFIG_PM_AUTOSLEEP=y`, then autosleep.
- Measured: about 83 % of the time asleep with Bluetooth off.
- Method: `stone-suspend-test.sh` (BOOTTIME minus MONOTONIC, `suspend_stats`, wakeup sources).
- Wake-on-WLAN (giuliac-ut): Wi-Fi dropped at every suspend without it.

**Droidian:** systemd/logind and phosh's idle handling, plus mobile-power-saver.

**Survey:** the kernel has `CONFIG_PM_AUTOSLEEP=y` and `CONFIG_PM_WAKELOCKS=y`; `/sys/power/autosleep` is `off`.

**Steps:**
1. Measure as stone-ut did, with the screen off and unplugged: time asleep, suspends, the SoC's `vmin` count, wakeup sources.
2. Decide how this image suspends: logind's suspend, Droidian's own mechanism if it has one, or autosleep. Then Wi-Fi, calls and SMS across a suspend.
3. Battery level, charging state and health in phosh and Settings; standby drain over a night.

**Found (2026-12-14): this image never suspends, by Droidian's design.**
- `droidian-quirks-systemd`'s `10-droidian-sleep.conf` forbids every systemd sleep state ("Droidian doesn't use conventional ways to sleep"). gsd-power's `sleep-inactive-*-type` is `nothing`. `/sys/power/autosleep` is `off`.
- mobile-power-saver's `android-cpuset` writes `disabled` to every device's `power/wakeup` ("the system never sleeps, only idles").
- With the screen off, the power saving is mobile-power-saver's: it freezes services and apps outside its blacklists (thawing them for 30 s every 5.5 min) and sets CPU, devfreq and RCU parameters.
- So what counts is how deep the SoC idles: Qualcomm's idle power collapse reaches the SoC's deepest state (`vmin` in `/sys/power/soc_sleep/stats`) without a suspend. stone-ut measured about 8 a second before it had autosleep. The USB cable prevents it, so every measurement here is unplugged.

**Tools:**
- `tools/stone-standby-test.sh` (`start`, unplug, `report`): a log every 10 s (battery current, capacity, voltage, `vmin`/`vlow`, suspends, cable, display, Wi-Fi) and the busiest interrupts, wakeup sources, cgroups and processes over the run.
- `tools/stone-standby-phases.py`: waits for the cable to come out, then runs phases, each turning one more thing off (fingerprint listening, the radio, Bluetooth), and restores everything. Per phase: the average current, the sleep counts per second (the SoC's and each subsystem's, `/sys/power/rpmh_stats/master_stats`), interrupts, the busiest processes.
- Both run outside `system.slice` (`--slice=stone-test`): the first run's logger was frozen by mobile-power-saver and wrote only during its thaws.
- The battery driver reports `current_now` in mA and `charge_counter` in mAh (the ABI says µA and µAh).

**First runs** (screen off, unplugged; Wi-Fi, mobile data and Bluetooth on):
- 46 min: about 80 mA on average (the charge counter fell 61 mAh), no suspend, and `vmin` 0.
- Phases of 4 min: 103 mA as is, 89 without fingerprint listening, 78 with the radio off too, 75 with Bluetooth off too. `vmin` stayed 0 in every phase.
- The modem's processor (`MPSS`) had never slept since boot, even with the radio off (`ofono` `Online` false). The SoC reaches `vmin` only when every subsystem sleeps. The audio and compute DSPs slept throughout.

**Cause: Wi-Fi power saving was off.**
- `iw dev wlan0 get power_save`: off. NetworkManager's default (`wifi.powersave` 0) leaves the driver's setting, and qcacld starts with it off.
- On this SoC the Wi-Fi firmware runs on the modem's processor (the WCN chip is driven through `icnss`). With power saving off, that processor never slept.
- `iw dev wlan0 set power_save on`: `MPSS` asleep 14–17 s of every 20, against 0.
- Fix: `etc/NetworkManager/conf.d/zz-stone-wifi-powersave.conf`, `wifi.powersave=3`, as on Android. Pings to the phone go from about 4 ms to 4–105 ms.

**Crash loops in the Android container** (each kept the CPU busy with the screen off):
- `vendor.cas-default` (item 12) aborts every 5.5 s, each crash with a tombstone.
- `vendor.dataqti` (`/vendor/bin/qti`, QTI's USB tethering bridge; stone-ut saw it too) exits with status 255 every 10 s. Each exit also runs `flags_health_check UPDATABLE_CRASHING` (`sys.init.updatable_crashing_process_name` names it). Mobile data does not use it.
- Fix: `usr/lib/droid-vendor-overlay/etc/init/stone-crash-loops.rc` stops each whenever it starts (`on property:init.svc.<name>=running`), since the APEX's `.rc` cannot be overlaid. Mobile data still works.

**Result** (phases of 6 min, unplugged, the screen off):

| | Before | After the fixes |
| --- | --- | --- |
| As is | 103 mA | **34 mA** |
| Without fingerprint listening | 89 mA | 38 mA |
| `vmin` | 0 | **8.9 a second** (as on stone-ut) |
| `MPSS` sleeps | 0 | about 5 a second |

- 34 mA is about 0.7 % of the battery an hour, about 6 days of standby from full.
- Fingerprint listening (item 14) costs nothing measurable now: the 14 mA of the first run was the modem's processor woken with the SoC.

**Battery readings:**
- UPower shows the right percentage, state, temperature, cycle count and capacity. Its low-battery policy uses the percentage (`UsePercentageForPolicy=true`), so the faults below change no action.
- Its rate and time estimates are wrong: from 0 to 2.3 W, and a time to empty from 31 minutes to 8 days. UPower reads `current_now` as µA, takes the mA value for a few mW, drops it, and estimates from 1 % capacity steps instead.
- The battery never sends a uevent. Xiaomi's `hq_charger_manager.c` lists 22 properties and handles 15. The others (first of them `input_current_limit`) log "batt power supply prop N not supported" and return `-EINVAL`, which aborts every uevent ("driver failed to report `input_current_limit' property: -22"). udev has no properties for the battery, so a udev rule cannot reach UPower, and UPower polls every 30 s. `current_now` is the fuel gauge's µA divided by 1000 on purpose.
- giuliac-ut's UPower patch (a udev property scales `current_now`) was built as upower +stone1 and installed, with `etc/udev/rules.d/60-stone-battery.rules`. It has no effect here, for want of the battery's uevents.
- The charger and fuel-gauge drivers also log about 8 lines per property read, about 11 lines a second with the cable out; journald's CPU follows.

**Decisions (the user, 2026-12-14):** build a kernel with the battery driver fixed; and try kernel autosleep.

**Kernel `#23`** (`kernel/patches/0016-power-supply-battery-abi-and-quiet-charger-drivers.patch`):
- It's stone-ut's `#21` (crDroid `42e99ef7`, `kernel/patches/0001`–`0015`, the same `.config`) plus 0016.
- **What 0016 changes:**
  - `hq_charger_manager.c` reports `current_now` in µA and `charge_counter` in µAh.
  - It returns `-ENODATA` for any property it doesn't handle, or that the fuel gauge or a charger chip fails to give, and the power_supply core skips those.
  - The per-read `pr_info`/`pr_err` lines in `hq_charger_manager.c`, `bq25890_charger.c`, `sc8551_charger.c`, `sm5602_fg.c` and `pd_policy_manager.c` become `pr_debug`.
- **`#22` is superseded:** it returned `-ENODATA` only in the `default:` case, and the next property, `constant_charge_current`, failed the same way.
- **The build:**
  - It's in a worktree of stone-ut's kernel checkout on the build drive (`kernel22/src`), with stone-ut's patches uncommitted as in stone-ut, so `HEAD` and the release string stay `5.4.283~positron/42e99ef7`.
  - The output is in `kernel22/out` and the build script is `kernel22/build.sh`; it uses stone-ut's toolchain (clang 21, `stone@stone-ut`).
  - `#23 SMP PREEMPT Mon Dec 14 17:10:33 EST 2026`, `Image` SHA256 `a5484b7d…8228`, kept as `out/kernel/Image-23` with `config-23`.
- **Compatibility:**
  - The `.config` is identical to `#21`'s.
  - `Module.symvers` has the same 14,416 symbols and CRCs, only in another order, so `#21`'s pinned `hci_vhci.ko` and `ntsync.ko` load (both checked).
  - All four charger drivers are built in.
- **The boot image:**
  - `boot/build.sh` pins `Image-23`; `boot-droidian.img` is `5c92db07…795d`. Its ramdisk is byte-identical to `3971221e…`'s (kernel `#21`, kept as `boot-droidian-k21.img`).
  - It was written to `boot_b` from the running system (`dd`, read back and checked).
- **Result:**
  - The battery sends uevents; udev has its `POWER_SUPPLY_*` properties (`CHARGE_COUNTER=4867000`).
  - There are no more "driver failed to report" lines.
  - Wi-Fi, mobile data, Bluetooth (`hci_vhci`) and the session came up as before.
  - UPower's rate is to be checked unplugged.
- **UPower:** giuliac-ut's patch is no longer needed. upower went back to Droidian's 1.90.7-1 (pin removed), and the udev rule was removed.

**`binder: <pid> RLIMIT_NICE not set`**, twice a second:
- It was phoc's `HwBinder` thread: binder raises a receiving thread to the caller's priority, and phoc had `RLIMIT_NICE` 0.
- `etc/systemd/system/phosh.service.d/20-stone-nice.conf` sets `LimitNICE=-20`. Raising the running phoc's limit with `prlimit` stopped the messages.

**Kernel log with the cable in, on `#23`:** about 860 lines a minute.
- What remains comes from Android's side for each power_supply uevent: healthd's `battery l=…` line, ueventd's "SELinux is disabled, skipping restorecon", and a `NetlinkListener`'s "recvmsg failed".
- With the cable in, the charger manager announces a change every 3 s; with the cable out, when the percentage moves or every 3 minutes.

**Autosleep trial 1** (live only; a reboot undoes it):
- **The setup:**
  - `tools/stone-autosleep-trial.py` writes `mem` to `/sys/power/autosleep`, and holds a `stone-awake` wake lock while the seat0 session's `IdleHint` is false or ofono has a call.
  - The 14 `power/wakeup` flags that `android-cpuset` turned off were turned back on (all but the audio codec misc devices, `dummy_hcd` and EUD).
  - `iw phy phy0 wowlan enable magic-packet` was set.
- **Result: no suspend succeeded, and the power key stopped working.**
  - From the unplug (17:48:18) to the forced reboot (18:11), the kernel tried 608 times and every attempt aborted. 348 aborted while freezing tasks; the wakeup sources named were `NETLINK` (170 pending), `eventpoll`, `qrtr_ws`, and the battery and fuel gauge (`sm5602_bat battery`, 50 pending, through the power_supply wakeup flags turned on).
  - The other 256 aborted in the device stage ("Some devices failed to suspend, or early wake event detected"), with the PMIC RTC as the last active source (888 mentions). That is how `alarmtimer_suspend` refuses when an alarm timer is due within 2 s.
  - Afterwards only the health HAL had an alarm timer (`CLOCK_BOOTTIME_ALARM`, every 60 s), so what armed alarms during the trial is unknown.
  - Each attempt froze and thawed all of userspace, about every 2 s.
  - From 17:49, phoc's libseat pings to logind timed out ("Ping failed: … NoReply", 468 times). At 18:11:04 it could not take any input device back ("Could not take device: Bad message" for `event1`–`event6`).
  - logind saw the power key at 18:11:08 ("Power key pressed short"), but phosh never got it: the display stayed off with the phone awake. The user forced a reboot.
- The kernel's autosleep retries at once after an abort, with no backoff.

**Decision (the user):** one bounded retry, stopped if suspends still mostly fail or anything breaks.

**Suspend trial 2** (`tools/stone-suspend-trial.py`; live only):
- **The setup:**
  - Suspend is driven from userspace as Android's `system_suspend` does: read `/sys/power/wakeup_count`, write it back, write `mem` to `/sys/power/state`.
  - It runs only while the session is idle, there is no call and the cable is out, with 5 s of grace after a resume, a backoff of 2 s doubling to 60 s after an abort, and a stop after 20 aborts in a row.
  - Only the power key, volume keys, RTC, USB, Type-C and Bluetooth UART wakeup flags were on (not the power supplies), with Wake-on-WLAN by magic packet.
- **Result:**
  - 10 attempts from 18:19 to 18:26, all aborted: 7 with `EBUSY` in the device stage, 2 while freezing tasks, 2 because a wakeup event came between reading and writing `wakeup_count`.
  - Each `EBUSY` came with about 10 events on the PMIC RTC's wakeup source, while the soonest alarm timer was minutes away (175–578 s) and no alarm timerfd was due. So it is not an alarm that is due. Most likely programming the RTC alarm fails on this image: in 5.4, `alarmtimer_suspend` returns the error of `rtc_timer_start()` and signals the RTC's wakeup source. Not traced further.
  - The 11th attempt (18:27:22) entered "suspend entry (deep)", and the journal ends there. The phone restarted by itself; the next boot began at 18:29:22, with nothing in pstore. The user saw the screen come on untouched: that was the reboot.
  - So the phone either failed in suspend or failed to resume. Under UT the same kernel suspended 212 times in 11 minutes, so the difference is on Droidian's side (the Android container's state, the services, or the RTC as this image leaves it). Not traced.
- **Conclusion:** both stop conditions were met. **This image keeps Droidian's idle-only model** (34 mA with the screen off, about 6 days). Nothing from the trials persists. A reboot undid their wakeup flags and Wake-on-WLAN, and the scripts stay in `tools/` for a later attempt.

**Battery readings on kernel `#23`** (unplugged, Droidian's UPower 1.90.7-1):
- UPower's rate reads µA now: 0.02–0.09 W with the screen off, about 1 W in bursts, 2 W with the screen on.
- Its time to empty still jumps (9 to 40 days with the screen off), because UPower uses the instantaneous current and the drain comes in bursts.
- The charge counter (µAh) agrees with the earlier measurements: 4 mAh in 7.7 minutes with the screen off, about 31 mA.

**Item 16, done:**
- Screen-off standby went from about 103 mA to 34 mA. The causes were Wi-Fi power saving off and two crash loops in the Android container.
- Kernel `#23` fixes the battery's units, its uevents and the charger drivers' logging.
- phoc's nice limit is raised.
- Suspend is not used.
- Left open: an overnight drain measurement, and the bursty time-left estimate.

**Regression (2026-12-16): standby doubled after Android's location test.** Runs with `/root/stone-standby-test.sh` (screen off, unplugged; reports in `logs/standby-20261216-*.txt` on the build drive):

| Run | Drain (charge counter) | vmin per second |
|---|---|---|
| Android running, after a day of tests | 71 mA | 0 |
| Android stopped, same boot | 64 mA | 0 |
| Fresh boot, nothing used | 21 mA | 9.7 |
| geoclue +stone1: Android running, after HERE maps found the location through it | 24 mA | 9.8 |

- **Cause: geoclue never stopped the GNSS engine.** Droidian's hybris source (`gclue_hybris_source_stop()`) called the base class's `start()` in place of `stop()` (since Droidian's `2f578dd`), so once any client had asked for an exact location the GNSS HAL navigated at 1 Hz until geoclue exited. Android's GNSS bridge (HERE maps in the browser) started it. geoclue never exits while another client stays connected (here, Settings' automatic time zone), and the SoC stayed out of vmin.
- **How it was found:** with the cable in the SoC never reaches vmin, and a subsystem's sleep *count* doesn't move while it sleeps throughout, so neither tells anything. The GNSS HAL's CPU time does: 0 ticks a minute on a fresh boot, 18–19 after the test even with location off. A client that starts geoclue and lets go reproduced it: the HAL kept its 5–6 ticks per 20 s after the client let go, and after it exited.
- **Ruled out on the way:** starting and stopping Android, a desktop session restart (with the camera provider refresh), the camera (host app; everything off again afterwards), and the DSPs (ADSP and CDSP 100% asleep with the screen off; ADSP is awake with the screen on, for the sensors).
- **Fix: geoclue +stone1** (`rootfs/patches/geoclue/0001-…`): `stop()` calls the base `stop()`, and the `setLocation` handler is removed on stop (it was added on every start). Checked: GNSS stops within 20 s of the last client letting go, and starts again for the next one in the same geoclue.
- **Starting geoclue with the screen off took 25 s,** so the first request after geoclue had exited timed out in D-Bus activation and failed. Two separate waits: (1) its network NMEA source connects to Avahi, which mobile-power-saver freezes; (2) its unit's sandbox builds a mount namespace, and each unmount there waits for an RCU grace period, about a second with the screen off (mobile-power-saver's RCU settings, see item 15). Fixes: `etc/geoclue/conf.d/90-stone.conf` switches the network NMEA source off (no such receivers on a phone), and `etc/systemd/system/geoclue.service.d/50-stone-stay.conf` runs geoclue with `--timeout 0` (it is not frozen, and idle it only waits on D-Bus). With the screen on, activation takes 0.4 s.
- **Upstream:** sent as https://github.com/droidian/geoclue/pull/4 (against `feature/next/2.7.2`; `droidian` has the same code; `feature/trixie/aidl` is right).
- **Confirmed (2026-12-16, the table's last row):** HERE maps in Android's browser found the location (the bridge, geoclue, GNSS), then the phone was locked and unplugged. Screen off for 43 minutes: 17 mAh by the charge counter, 24 mA; vmin 9.8 per second; the GNSS HAL used no CPU afterwards. Android running costs about 3 mA over a fresh boot without it.

**Session crashes from Android's browser (2026-12-17).** Downloading in Jelly, then opening its downloads page or a new tab, crashed the whole session three times (phoc: `double free or corruption`, then two segfaults) and once only Android (all its windows gone). Two causes:
- **The trigger, a protocol error from Android's hwcomposer.** Freezing a card copied the buffer of the task's *last* layer (with Jelly's menu open, the popup) under the main layer's full-window crop: `wp_viewport@36: error 2: source rectangle out of buffer bounds` in the hwcomposer's log, phoc's "error in client communication", every Android window gone, and phoc's cleanup sometimes crashing. Fixed in images +stone15 (`hardware_waydroid/0007`); a plain kill of the hwcomposer leaves phoc running, so phoc's own fault is in the protocol-error path and is no longer reached.
- **A use-after-free in Adreno's driver (the same night, with a core dump).** phoc crashed in `libgsl.so` (Adreno's userspace driver, through libhybris), freeing the texture of an Android buffer: `subsurface_handle_parent_commit` → `client_buffer_destroy` → `gles2_texture_destroy` → `wlr_egl_destroy_image` → `eglDestroyImageKHR`. The hwcomposer destroyed a `wl_buffer` while phoc still used it (right after attaching the next one, on a sync subsurface), and wlroots dropped its reference to the native buffer with the resource; the EGLImage then held the last one, and Adreno's `eglDestroyImage` frees the buffer before it is done with it (on Android, SurfaceFlinger always holds another reference, so the driver bug never shows). Fixed on both sides: wlroots keeps the native buffer until the `wlr_buffer` is gone (+stone4, `rootfs/patches/wlroots/0004-…`) and the texture keeps the `wlr_buffer` locked until its EGLImage is destroyed (+stone5, `0006-…`: with +stone4 alone the crash came back with the same stack, because a surface unlocks its buffer, and the client gets its release, right after the import), and images +stone16 destroy a GPU buffer only after its `wl_buffer.release` (`hardware_waydroid/0008`). Android's log buffer was too small to keep the minutes before the second crash (256 KB; `logcat -G 16M` for the next one).

**Still open: the libgsl crash came back once more with wlroots +stone5** (2026-12-17 02:49, then not again with the same actions), identical stack and instruction (`libgsl.so+0x1f133c`, reading `[x20+24]` with `x20 = 0x31`). The object Adreno's `eglDestroyImage` works on (`x1`) has the layout of a freed small heap block (its own address twice, then the next chunk's size, `0x31`): a driver-side object already freed when the image is destroyed. What it is not:
- the native buffer freed under the image: +stone4/+stone5 keep it alive until after `eglDestroyImage`, and the crash still came;
- two EGLImages of one buffer sharing driver state: a standalone test (`/tmp/eglt/eglimg2.c` on the phone, libhybris `null` platform) made two images from one buffer, and from two imports of its handle, bound each to a texture and destroyed both, without a crash.
Not reproduced on purpose: app churn, a background card kept still while Android draws, Jelly's menu → New tab. Left for later: a core with symbols for the Adreno frames is not possible (vendor blobs), so the next step would be logging every `eglCreateImageKHR`/`eglDestroyImageKHR` in wlroots (buffer, image, thread, context) and catching a double destroy or an image destroyed on another context. The fixes made on the way stay (they correct real bugs): images +stone15/+stone16, wlroots +stone4/+stone5, the memory reserve. When phoc crashes the whole session restarts, and Android with it, so Android's log of the minutes before is lost; a core needs `LimitCORE=infinity` for `phosh.service` and `kernel.core_pattern` set (both runtime only now). The core was found with `LimitCORE=infinity` for `phosh.service` (a runtime drop-in) and `core_pattern` set to `/var/crash/core.%e.%p.%t`; the Adreno frames have no symbols, so the stack was resolved by hand against `/proc`'s mappings in the core and the wlroots debug symbols.
- **The free-memory reserve.** Qualcomm's post-boot script sets `vm.watermark_scale_factor` to 1 and expects Android's system_server to set `vm.extra_free_kbytes`; under Halium nobody did, so only about 11 MB stayed free. With large downloads in the file cache, phoc's atomic GPU allocations failed (`page allocation failure` in `kgsl_ioctl_gpuobj_import`) and processes stalled in direct reclaim (430 times in one boot). `etc/sysctl.d/60-stone-extra-free-kbytes.conf` sets 28590 kB, the value stock Android computes for this display: the kernel now keeps about 42-45 MB free.

## 17. USB: MTP and the network gadget

**stone-ut** (`roadmap-hardware-2.md` item 2): kernel patch 0007 adds `f_mtp`. With MTP and adb working side by side, the PC sees the phone.

**Droidian:** `mtp-server` (libmtpserver). This image uses `stone-usbnet.service`, an NCM gadget for ssh over USB, and phosh's USB settings may expect Droidian's own gadget setup.

**Steps:**
1. See what claims the gadget: `stone-usbnet` versus Droidian's USB handling and mtp-server.
2. Offer MTP next to NCM, or switch between them. The PC should see the phone's storage.

**Found (2026-12-14):**
- **The kernel:** it has patch 0007's `f_mtp` (`CONFIG_USB_CONFIGFS_F_MTP=y`: the `mtp` configfs function and `/dev/mtp_usb`), and FunctionFS.
- **Droidian's MTP:**
  - `mtp-server` (user service, started with the session) serves `/dev/mtp_usb` and polls for it every 5 s.
  - `mtp-configfs@<mode>.service` builds its own gadget `g1` with either RNDIS or MTP, and takes the UDC. It acts only on devices that ship `/usr/lib/droidian/device/mtp-supported`; on this one it logs "MTP not supported. exiting", which keeps our NCM gadget safe.
- **Droidian's `mtp-server` (`2b0f798`) as shipped:**
  - It offers the user's whole home folder, dotfiles included (`.ssh`, `.bash_history`, `.config`, `.local`), plus each card under `/media/<user>/`, to any computer, also while the phone is locked: its "device was unlocked, adding storage" is a log line, not a check.
  - It takes its names from `ro.product.model`, which is `lineage_stone` on this Halium build. So is the pretty hostname, so Bluetooth and Settings showed `lineage_stone` too.

**Fixes:**
- **`usr/lib/stone/usbnet.sh`:** the `mtp.gs0` function in configuration `c.1` after NCM (NCM keeps interfaces 0 and 1), and the composite device class `EF/02/01` that Windows wants for a device with interface associations. The configuration is called `ncm+mtp`.
- **mtp-server +stone1** (`rootfs/patches/mtp-server/0001`–`0004`):
  - 0001: hidden files and folders left out.
  - 0002: the storages are offered only while seat0's active session is unlocked (logind's `LockedHint` through sd-bus), and withdrawn when it locks or logind cannot be read. It also fixes a card being added twice, and a removed card never being offered again.
  - 0003: the device is named after `PRETTY_HOSTNAME`, and the home storage is "Internal storage".
  - 0004: the home folder's contents are at the storage root.
- **`setup-stone.sh`:** `PRETTY_HOSTNAME="Redmi Note 12 5G"` in `/etc/machine-info` (device-chassis-handset's conffile, `CHASSIS=handset` kept). Only hostnamed and GNOME Settings set it, on request.

**Result** (computer: KDE's `mtp:/`, libmtp; after a reboot as well):
- `lsusb`: NCM's two interfaces and a vendor interface "MTP". udev's `mtp-probe` marks the device `ID_MTP_DEVICE=1`.
- ssh over NCM works with MTP in the same configuration.
- The computer sees "Redmi Note 12 5G" with "Internal storage" (Desktop, Documents, Downloads, Music, Pictures, Public, Templates, Videos, no dotfiles) and the microSD card (`A0F3-F9B7`).
- A file from the phone read correctly, and a 3 MB upload arrived with the same SHA256.
- Locked: no storage (asked afresh). Unlocked: both storages again. `mtp-server` logs "session locked, withdrawing storage" and "session unlocked, offering storage".
- KDE's `kmtpd` keeps its storage list until it reconnects; it does not act on the phone's StoreRemoved event.
- Bluetooth now advertises "Redmi Note 12 5G".
- **Seen on the way:** the card is mounted `vfat` with `flush` (item 18).

## 18. MicroSD

**stone-ut** (`roadmap-hardware-2.md` item 4): detection and mount were fine. udisks' vfat `flush` option cost 100 ms per written file; `/etc/udisks2/mount_options.conf` drops it. `exfatprogs` was missing, so cards got formatted as FAT32.

**Step:** a card in the slot, the mount options, and the same small-file test. Carry `mount_options.conf`.

**Found (2026-12-14), the same 64 GB card (`SD64G`, FAT32 `A0F3-F9B7`):**
- udisks 2.10.1 mounts it at `/media/droidian/A0F3-F9B7` with udisks' built-in vfat options, `…,shortname=mixed,showexec,utf8,flush,errors=remount-ro`.
- The kernel has `vfat` and `exfat`. Neither `dosfstools` nor `exfatprogs` is installed, so the phone could neither check nor format a card in either filesystem.
- **200 × 64 KB, written as the user** (`/tmp/sdsmall.py`: write and close each, sync, verify): 20.34 s write+close, 0.20 s sync, **102.7 ms per file**. Internal storage: 1.5 ms per file.

**Fixes:**
- `etc/udisks2/mount_options.conf`, stone-ut's: udisks' vfat default without `flush`.
- `dosfstools` and `exfatprogs` installed by `setup-stone.sh`; nothing removed.

**Result** after remounting as the user: the options have no `flush`. 0.36 s write+close, 1.00 s sync, **6.8 ms per file**, contents verified (stone-ut: 6.6).
- The trade-off, as on Android: written data goes out with normal writeback (about 30 s), so eject before pulling the card.
- On the way, the kernel said the volume "was not properly unmounted". The card was mounted through this session's forced reboots (the suspend trials); a clean unmount clears the flag. Not checked with `fsck.vfat`.

**Seen on the way:**
- mobile-power-saver freezes `udisks2.service` with the screen off. Unmounting and mounting from ssh hung until it was thawed (it froze again during the remount, so the mount waited 2.5 minutes). A card inserted with the screen off is mounted at the next thaw (30 s every 5.5 min) or when the screen comes on, so udisks is left off the blacklist.
- During that wait, new ssh connections stalled before the banner for a minute or two; not traced.

## 19. Wi-Fi network list

**stone-ut** (`roadmap-hardware-2.md` item 12): NetworkManager also managed qcacld's second station interface `wlan1`, so every network was listed twice. `unmanaged-devices=interface-name:wlan1` fixed it.

**Survey:** `wlan1` and `p2p-dev-wlan1` are managed here too.

**Step:** carry the NetworkManager drop-in; the user checks the list in phosh.

**Found (2026-12-14):**
- The user saw two Wi-Fi adapters with the same network list, not one doubled list.
- `iw dev` on `phy0`: `wlan0` and `wlan1` (managed), `p2p0` (P2P device), `wifi-aware0` (NAN). `wlan1` comes from the vendor's `gEnableConcurrentSTA=wlan1` (Android's dual-STA).
- NetworkManager managed `wlan0`, `wlan1`, `p2p-dev-wlan0` and `p2p-dev-wlan1`, and `wpa_supplicant` scanned on both stations.

**Fix:** `etc/NetworkManager/conf.d/stone-wlan1-unmanaged.conf` (stone-ut's, comment adapted), `[keyfile] unmanaged-devices=interface-name:wlan1`. stone-ut's Wake-on-WLAN file is not carried: this image does not suspend (item 16).

**Result:**
- Live (`nmcli general reload conf`): `wlan1` unmanaged, `wlan0` stayed connected.
- After a reboot: NetworkManager has `wlan0` and `p2p-dev-wlan0` only (`p2p-dev-wlan1` is gone), and `wpa_supplicant` runs on `wlan0` alone.

## 20. Bluetooth LE keyboards and call volume

**stone-ut** (`roadmap-hardware-2.md` item 13):
- `/dev/uhid` 0660 `3011:3011` (from `ueventd.rc`); bluetoothd, bounded to two capabilities, couldn't open it, so an LE keyboard typed nothing. `71-stone-uhid.rules` sets the owner to root.
- Headset call volume over `+VGS` through Sailfish ofono's `sailfish_bt`.

**Survey:** `/dev/uhid` is `uhid:android_uhid` 0660. Droidian's ofono has no `org.nemomobile.ofono.bluetooth.CallVolume` (item 7).

**Steps:** pair an LE keyboard and type; carry the uhid rule if needed. Call volume needs another route to `+VGS` (ofono's handsfree audio API or PulseAudio's HFP volume).

**LE keyboard (2026-12-14):**
- The keyboard (`BT5.0_3`) connected but typed nothing, as on UT before its fix. bluetoothd logged "input-hog profile accept failed".
- `/dev/uhid` was `uhid:android_uhid` 0660, from Droidian's `70-droidian.rules` (Android's `ueventd.rc`), and `bluetooth.service` bounds bluetoothd to `CAP_NET_ADMIN` and `CAP_NET_BIND_SERVICE`.
- Fix: `etc/udev/rules.d/71-stone-uhid.rules`, stone-ut's: root owns `/dev/uhid`, Android's group keeps its access.
- After applying it to the existing node and reconnecting, the keyboard got its four input devices (Keyboard, Consumer Control, Mouse, System Control). The user confirmed it types.

**Headset call volume (2026-12-14):**
- The survey (and item 7) were wrong. `org.nemomobile.ofono.bluetooth.CallVolume` is in this ofono (`sailfish_bt`, built in), but it appears on the modem only while a hands-free headset is connected. Its only method is `SetProperty`, plus a `PropertyChanged` signal.
- With the earbuds connected, `SetProperty SpeakerVolume` 7 and 9 went out as `+VGS:7` and `+VGS:9` (btmon).
- `call_volume.py` and `call-audio-router.py` (item 7) already set it during a call on the Bluetooth port: the phone-role volume maps linearly to 0–15.
- Call test: the user's volume keys changed the call volume in the earbuds. The router logged 56 %, 76 %, 96 % and back, giving gains 8, 11, 14, 11, 8, 5. btmon showed `+VGS:2` to `+VGS:14` for each step.
- **Not done:** the phone does not follow volume changes made on the headset (`AT+VGS` from it; ofono's `PropertyChanged`). The user's earbuds have no volume controls to test it with.
- **Seen after hang-up:** the router released SCO, reopened `source.fake.sco` for about half a second, then released it again. It looks harmless; not traced.

## 21. NFC: hide it on this SKU

**stone-ut** (`roadmap-hardware-2.md` item 9): no chip on `sunstone_cn`. The vendor HAL still answers, so nfcd published an adapter and Settings showed a switch that did nothing. Fix: nfcd's unit runs only if `/dev/st21nfc`, `/dev/nq-nci` or `/dev/nfc-nci` exists; the node appears only when a chip answered.

**Survey:** nfcd runs, and there is no `/dev/st21nfc`.

**Step:** carry the condition drop-in; check that phosh and Settings show no NFC.

**Found (2026-12-14):**
- `nfcd` (nfcd 2, nfcd-binder-plugin 1.1.9) runs and owns `org.sailfishos.nfc.daemon`, `org.sailfishos.nfc.settings` and `org.neard`.
- No `/dev/st21nfc`, `/dev/nq-nci` or `/dev/nfc-nci`. The `st21nfc` I²C driver is registered but bound to nothing; its devicetree node is `ok`, and no chip answered the probe.
- No D-Bus activation file for these names, and nothing else depends on `nfcd`.

**Fix:** `etc/systemd/system/nfcd.service.d/zz-stone-nfc-hw.conf` (stone-ut's): `ConditionPathExists=|` for the three nodes.

**Result:** after `daemon-reload`, `systemctl start nfcd` leaves it inactive, and no NFC name remains on the system bus. The vendor's NFC HAL still runs in the container, as on stone-ut.

**The user: Settings still had an NFC switch.**
- It is Droidian's own panel in gnome-control-center (`panels/nfc/cc-nfc-panel.c`, "Enable NFC Server", which runs `systemctl enable --now nfcd`). `shell/main-droidian.c` registers it with no visibility function, so it shows on every device, chip or not.
- Settings skips a panel whose `gnome-<name>-panel.desktop` GIO cannot load ("Ignoring broken panel … missing desktop file"). GIO treats a `Hidden=true` entry earlier in `XDG_DATA_DIRS` as deleted, and the session has `/usr/local/share/` before `/usr/share/`. Tested: with such an entry, `Gio.DesktopAppInfo.new("gnome-nfc-panel.desktop")` returns NULL.
- Fix: `stone-nfc-panel.service` runs `usr/lib/stone/nfc-panel.sh` at boot. It writes that `Hidden=true` entry to `/usr/local/share/applications/` when none of the three NFC nodes exists, and removes it when one does. So a unit with a chip keeps the panel and a working `nfcd`.

## 22. IR emitter

**stone-ut** (`roadmap-hardware-2.md` item 9):
- `/dev/lirc0` (mainline `ir-spi`).
- The vendor HAL (`consumerir.holi.so`) is written for Xiaomi's driver variant, so it can't transmit on this kernel.
- `stone-ir` drives `/dev/lirc0` in pulse mode (Samsung and NEC encodings, raw). It switched a Samsung TV off and on.

**Survey:** `/dev/lirc0` exists; the HAL is registered.

**Step:** carry `stone-ir`; the user tests with a TV. A remote app for phosh is a separate project.

**Found (2026-12-14):**
- `/dev/lirc0` is `root:video` 0660, and the default user is in `video`.
- `stone-ir info` as the user: features `0x302` (send pulses, set carrier, set duty cycle), as on UT.

**Fix:** `usr/bin/stone-ir`, stone-ut's (docstring adapted). No udev rule needed.

**Result:** `stone-ir raw 38000 500 500 500` as the user sent a frame (no short write).

## 23. Vibration and haptics

Not an item in stone-ut. Droidian: feedbackd on the vendor's AIDL `android.hardware.vibrator.IVibrator/default`; there is also `/sys/class/leds/vibrator`. Check: haptic feedback on the keyboard, and vibration for calls and notifications.

**Found (2026-12-14):**
- The user felt the motor on a failed fingerprint scan.
- feedbackd 0.8.1 (Droidian's hybris backend) uses the AIDL vibrator. Its log shows the HIDL vibrator, `vibratorfeature` and every light HAL missing (this phone has no notification LED), plus GLib assertion warnings (`g_udev_device_get_sysfs_path`) at start; harmless.
- The kernel driver is `qcom,qpnp-vibrator-ldo-v2` (`/sys/class/leds/vibrator`). It stretches any vibration shorter than 50 ms to 50 ms (`QPNP_VIB_MIN_PLAY_MS`), and reading `duration` gives the time left.
- `fbcli -E <event> -t 2` as the user, with `duration` sampled every 30 ms:
  - `button-pressed` (the theme's 7 ms keyboard tap) gave a 50 ms vibration;
  - `message-new-instant` and `phone-incoming-call` drove it with their patterns.
- **Nothing to fix.** The 50 ms minimum is the driver's; Android goes through the same driver.

## 24. Display: refresh rate, cutout, GPU APIs

**stone-ut** (`roadmap-hardware-2.md` items 10, 11, and `roadmap-release.md` items 16 and 21):
- 120 Hz needed a Mir fence fix and a GPU governor setting (`mod_percent` 200).
- 60 Hz boots flickered until kernel patch 0008, which is in kernel `#21`.
- Lomiri's panel needed the cutout in deviceinfo.
- GLES 3.2 and Vulkan 1.1 were hardware; desktop GL was llvmpipe.

**Droidian:** phoc's hwcomposer backend. Stage 4 found 120 Hz out of the box (DRM modes `1080x2400x120` and `x60`). `phosh.service.d/50-notch.conf` already points phosh at `/var/lib/droidian/phosh-notch`.

**Steps:**
1. Measure frame pacing while scrolling at 120 Hz (and the GPU clock).
2. Is there a way to choose 60 Hz?
3. Check that the top bar avoids the camera hole.
4. Probe GLES, Vulkan and desktop GL for apps.

**Refresh rate (2026-12-14).** The user: stuck at 120 Hz, and it must switch to 60 Hz and back with no reset or reboot.

**Found:**
- phoc runs wlroots' hwcomposer backend (`WLR_BACKENDS=hwcomposer,libinput`, `libhwc2` and Halium's `libhwc2_compat_layer.so`). libhwc2 can only read the active config (`hwc2_compat_display_get_active_config`), and Droidian's wlroots logs "Refresh rates are not supported". So the compositor, and Settings' display panel through phosh, see one mode.
- The kernel's DSI connector lists four modes: 120 and 60 Hz, two pixel-clock variants each.
- stone-ut's route, `vendor.display.config@2.0::IDisplayConfig` on hwbinder (`usr/lib/stone/display-mode.py`), lists configs `#0`/`#1` 120 Hz and `#2`/`#3` 60 Hz, active `#0`. It works as the user.
- On Droidian the script failed. `python3-gbinder` 1.1.2's buffer calls (`append_hidl_vec` and the like) cast the Python object itself to `void*` (`<const void*>base`, fixed upstream later), so they sent the object's memory, and the composer answered `perform()` with `-22`. Reading the empty reply then crashed the binding.
- Fix: `display-mode.py` talks to libgbinder 1.1.45 through ctypes instead.

**Live switching works, both ways:**
- `display-mode.py set 60` changes the composer's active config at once, and the panel switches at the composer's next commit. With a static screen nothing commits, and phoc ignores the composer's refresh request, so the first drawn frame (a notification, in the test) applies it.
- The panel's vsync period, from `vsync_event` timestamps in `/sys/class/drm/sde-crtc-0`: 8.36 ms at 120, then 16.74 ms after one frame. The kernel sent the panel's 60 Hz command (`dsi_set_backlight_control: refresh_rate = 60`; kernel patch 0008's path).
- Back to 120: 8.35 ms. No reset, and phosh and apps kept running.

**The switch: a quick settings tile** (the user's choice):
- `rootfs/packages/phosh-refresh-rate-quick-setting/`: package `phosh-stone-refresh-rate-quick-setting`, plugin `stone-refresh-rate-quick-setting`.
- It shows "120 Hz" or "60 Hz" (active at 120), and a tap runs `display-mode.py set`. The tile redrawing is the frame that applies the new mode.
- The choice is kept in `~/.config/stone/refresh-rate`. At phosh's start the plugin reads the composer's rate and, if the saved one differs, sets it again: the composer starts at 120, and restarts with phoc.
- **Headers:** `phosh-dev` ships only `phosh-plugin.h`, so `quick-setting.h`, `status-icon.h` and `status-page.h` are copied from Droidian's phosh at the installed commit (`cf38ab59`, upstream 0.49.0 plus one commit). The package depends on `phosh (>= 0.49), phosh (<< 0.50)`.
- **Version 1 stopped phosh:** it called `phosh_quick_setting_set_status_icon()`, which phosh does not export ("symbol lookup error"); phosh's own plugins set it in their UI templates. The tile was removed from the list and phosh restarted, and the shell came back.
- **Version 2** sets the `status-icon` property instead. `debian/rules` fails the build if the plugin needs a `phosh_*` symbol that `/usr/libexec/phosh` does not export. It was installed with a watchdog that would have removed the tile again; phosh came up with the plugin loaded.
- Enabled by `usr/share/glib-2.0/schemas/20_stone_phosh.gschema.override` (Droidian's three tiles plus this one). Phosh scans its plugins only at start, so a newly installed plugin needs a phosh restart; the image has it from the first boot.

**Frame pacing (step 1), measured on the way** (a GTK 4 window redrawing every frame, its frame clock's intervals):
- About 45 fps at 120 Hz (median interval 23 ms, p10 16.8 ms) and 41 fps at 60 Hz.
- With the GPU governor's `mod_percent` at 200 (stone-ut's fix), the GPU reached 700 MHz but the rate only went to 48 fps, so the GPU clock is not the main limit here.

**User (2026-12-14):** the swipe-up gesture and app switching are clearly smoother at 120 Hz than at 60. The Software app ran at about 20 fps.

**GTK 4 renderers:**
- Software uses the GPU: Adreno's GLES through libhybris, with GTK's `gl` renderer, which the session sets (`GSK_RENDERER=gl`, `GDK_GL=gles`).
- The test window at 120 Hz: `gl` 47 fps, `ngl` 51, `vulkan` 50, `cairo` 79. The GPU renderers never presented two frames 8.3 ms apart (p10 16.4–16.7 ms); `cairo` did.
- libhybris' Wayland EGL platform keeps 3 buffers and honours GTK's swap interval 0, so it was not the limit. The display committed as many frames as the client presented (43–45/s).

**Cause: phoc waited on the previous frame's present fence.**
- Droidian's wlroots (`backend/hwcomposer/hwcomposer2.c`, `hwcomposer2_present()`) presents frame N, then calls `sync_wait()` on frame N-1's present fence with no timeout. stone-ut found the same wait in Mir's Android platform.
- **Live test:** a copy of `libwlroots.so.12a` with that call's timeout at 0 (`mov w1, w21` → `mov w1, #0` at `0x6b670`), bind-mounted over the original, then phosh restarted.
  - The test window went to `gl` about 90 fps, `ngl` 107 and `cairo` 115 at 120 Hz, and `gl` 55 and `ngl` 57 at 60 Hz (median 16.68 ms).
  - Once, right after the first restart, the test window got a single frame and the display committed none (not explained). After the next phosh restart, every test was normal.
- User: Software scrolls much smoother (about 30 fps), no freezes.
- **Fix:** libwlroots12a +stone1 (`rootfs/patches/wlroots/0001-…`) closes the previous fence without waiting. Back pressure stays: the present fence goes to the client target buffer (`HWCNativeBufferSetFence`), which the EGL platform waits on before reusing it.
- The frame scheduler still predicts vsyncs from the refresh period read at start (`hwc_refresh`), so after a switch to 60 Hz it aims at a 120 Hz rhythm. It measured fine (55–57 fps at 60 Hz) and was left alone: the vsync callback runs on a binder thread, and the backend has no safe place to re-read the active config.

**The GPU governor (stone-ut's "double load"), with phoc fixed:**
- `mod_percent` 100: 86–92 fps, GPU at 266–390 MHz.
- `mod_percent` 200: 113–114 fps (p90 8.5 ms), GPU at 700 MHz under load and back to 266 MHz when idle.
- mobile-power-saver switched the GPU's devfreq governor to `powersave` with the screen off and back to `msm-adreno-tz` with it on. `mod_percent` exists only under `msm-adreno-tz` and comes back at 100 after each switch.
- **Fix:**
  - `5900000.qcom,kgsl-3d0` is in mobile-power-saver's `devfreq-blacklist` (`20_stone_mobile_power_saver.gschema.override`), so the GPU keeps `msm-adreno-tz` (idle at its lowest clock with the screen off).
  - `stone-gpu-governor.service` (`usr/lib/stone/gpu-governor.sh`) sets `mod_percent` to 200 at boot.
  - Tested: with the screen off the GPU stayed on `msm-adreno-tz` at 200 while UFS and the card went to `powersave`. With it on again, still 200.

**With libwlroots12a +stone1 installed** (live patch removed, phosh restarted under a rollback watchdog; pinned), and `mod_percent` 200: the test window at 120 Hz did `gl` 111–113 fps, `ngl` 116, frames 8.3 ms apart (p90 8.5 ms). Same as the live patch.

**Software, still about 27 fps** (user: smoother than before, not smooth; Firefox is smoother). Sampled every second during 20 s of scrolling:
- Software's main thread about 40 % of a core (no other thread busy), phoc 11–15 %, GPU at 700 MHz, display 25–28 fps.
- Neither the CPU nor the GPU is saturated: the frame's work runs in series.
- libhybris' Wayland EGL platform, in `queueBuffer()` (inside the app's `eglSwapBuffers()`), waits for the buffer's render fence (`sync_wait(fenceFd, -1)`) before attaching it, since the compositor takes no fences. So the app's main thread blocks while the GPU draws every frame, and a frame takes the app's CPU time plus the GPU's (Software: about 15 + 20 ms).
- Firefox renders on its own threads (its main thread does not wait on the GPU), and feels smoother.
- Overlapping the two needs the fence passed to the compositor (Wayland explicit synchronization) through libhybris, wlroots and phoc. A project of its own; not started.
- GTK's `ngl` renderer (faster in the test window) showed Software as a grey window with nothing drawn, which is probably why Droidian's session forces `GSK_RENDERER=gl`. It stays.
- kgsl's `gpu_busy_percentage` read about 55 % even while idle, so it was not used.
- **Big-core pinning test** (the user scrolled 40 s while Software's main thread was pinned to the A78 cores 6–7 and unpinned, alternating every 10 s):
  - pinned: 33.2 fps on average over 44 s, main thread 37 %;
  - unpinned: 29.9 fps over 48 s, 40 %, within the noise (single seconds ranged from 10 to 89 fps either way).
  - Unpinned, the scheduler already ran it on cores 6 and 7 in every sample. Core placement is not a factor. The user saw no difference.
- **Clock test** (the A78 cluster, `policy6`, held at its top clock through `scaling_min_freq` 2016 MHz, alternating every 10 s with the normal 691 MHz minimum and schedutil):
  - top clock: 27.6 fps on average over 33 s, main thread 46 %;
  - normal: 23.8 fps over 35 s, 50 %, at 1457 MHz on average.
  - About 15 % more frames; the user felt no difference.
  - At full clock the main thread still did about 17 ms of work per frame (46 % of a core at 27.6 fps). A foreground boost (as Android's) would buy little here.
- **Where the limit is:**
  - The app and toolkit, on any OS: GTK 4 does layout, styling and render-node building on one main thread, about 15 ms a frame for Software's pages, against 8.3 ms at 120 Hz.
  - On Halium, on top, libhybris' wait on the render fence, so the GPU time adds to it instead of overlapping (Mesa on mainline orders that in the kernel).
  - The compositor and the driver are no longer the limit.

**Camera cutout (2026-12-14).** The user: the top bar is about the right height, but the clock sits right on the camera hole.
- phosh lays out its top bar from gmobile's display-panel description. Droidian's libgmobile 0.4 reads it from `/usr/lib/droidian/device/phosh-notch/halium.json` (a device adaptation's) or `/var/lib/droidian/phosh-notch/halium.json` (generated), on top of its `<compatible>.json` lookup (this device tree is `qcom,blair-qrd`).
- Droidian's `getcutout` package writes the generated file at first boot (a run-once script):
  - `minui-getres` writes `width` and `height` into `/var/lib/droidian/phosh-notch/`;
  - `getcutout` then reads Android's `config_mainBuiltInDisplayCutout` from the vendor's overlays with `getoverlay`.
- Here `getoverlay` died (SIGSEGV) on `SystemUIOverlayStone.apk`, and `getcutout` does not catch that, so no `halium.json` was ever written. It also returned nothing at all from `FrameworksResOverlayStone.apk`.
- That overlay's `resources.arsc` holds `M 0,0 H -25 V 77 H 25 V 0 H 0`: a 50 × 77 px rectangle at the top centre, crDroid 14's approximation. stone-ut (crDroid 16's overlay) had the camera as a 50 px circle centred at y 52, and a `rounded_corner_radius` of 102 px.
- Fix: `usr/lib/droidian/device/phosh-notch/halium.json`:
  - 1080 × 2400, 70 × 154 mm;
  - `border-radius` 102 (libgmobile 0.4 knows only that key, not `corner-radii`);
  - the camera as that circle (`M 515 52 A 25 25 0 1 0 565 52 A 25 25 0 1 0 515 52 Z`).
- phosh restarted with it, no errors.
- User: the clock moved to the side, clear of the camera.

**GPU APIs for apps (step 4, 2026-12-14),** probed as the user in the session:
- **GLES, hardware.** `eglinfo -p wayland`: EGL 1.5 "Android META-EGL" (libhybris, through glvnd's `10_libhybris.json`); `Adreno (TM) 619`, OpenGL ES 3.2 V@0530.0, GLSL ES 3.20. The only client API is `OpenGL_ES`. GTK, Firefox and most Wayland apps use this.
- **Vulkan, none.**
  - The Khronos loader (`libvulkan1` 1.4.309) is installed, but there is no ICD (`/etc/vulkan/icd.d` empty, no other ICD directory). GTK's Vulkan renderer fails with `VK_ERROR_INCOMPATIBLE_DRIVER` and falls back to `ngl`, so the earlier "vulkan" frame rates were `ngl`.
  - The vendor has `vulkan.adreno.so`, and libhybris' source has Vulkan support (`hybris/vulkan`: a `libvulkan.so` that wraps the Android driver, with a Wayland platform), but Droidian's libhybris package does not ship it. stone-ut had hardware Vulkan 1.1 through UBports' `libvulkan1-hybris`, which replaces the loader.
  - On Droidian that would mean replacing Debian's `libvulkan1`, or making libhybris' wrapper load as an ICD under the Khronos loader (it exports `vkGetInstanceProcAddr`, the loader's legacy ICD interface). A project of its own; not started.
- **Desktop OpenGL, software.** Wayland EGL offers none (only `OpenGL_ES`). Through Xwayland (`DISPLAY=:0`), `glxinfo`: Mesa llvmpipe (LLVM 19.1.7), OpenGL 4.5 core, "Accelerated: no", as on stone-ut. Adreno has no desktop GL driver; hardware desktop GL would need Mesa's Zink over a Vulkan driver, so Vulkan first.

## 25. Checks with no known problem

From stone-ut's feature lists (`roadmap-hardware-2.md` item 9, `roadmap-release.md` item 11):
- second SIM: calls, data, VoLTE, and its call audio (`VoiceMMode2`; the router has `sub2`);
- hotspot; flight mode;
- offline charging: what boots with `androidboot.mode=charger`;
- shutdown and the clock afterwards. stone-ut had the vendor's `time_daemon` resetting the clock to 1970 at container start; Droidian ships `init.time_daemon_disabled.rc`, so check only;
- wired headsets: 3.5 mm and USB (stone-ut `roadmap-hardware.md` item 6; the UCM profile has the ports);
- other Bluetooth headsets.

**Checked (2026-12-15):**
- **Wired headsets:** tested by the user, working.
- **Other Bluetooth headsets:** none at hand; not checked.
- **Flight mode:** on and off from quick settings, working (the user).
- **Hotspot:** quick settings' tile; NetworkManager's `Hotspot` connection (AP mode, which the Wi-Fi chip lists), SSID "Redmi Note 12 5G", 2.4 GHz channel 13, WPA-PSK, shared mode (10.42.0.1/24, dnsmasq DHCP, MASQUERADE out through `rmnet_data1`). The user's iPhone played a YouTube video through it: 2.6 Mbit/s over 10 s on both the hotspot and the mobile side (LTE, signal 1 %). Clients get IPv4 only (`ipv6.method auto`); enough for it.
  - **With the screen off** (3-minute logger outside mobile-power-saver's reach): the screen off at 01:56:31, apps and services frozen 01:57:04-01:58:49. Traffic went on through the freeze in YouTube's bursts (10.2 and 7.6 Mbit/s), the iPhone stayed associated, NetworkManager was never frozen, and the video did not stop (the user).
- **Wall clock (how):** the PMIC's RTC (`rtc-pm8xxx`, pmk8350) counts from 1970 and cannot be set (4069078 s on 2026-12-15). Droidian's `timekeeper.service` stores the offset to real time in `/userdata/android-data/time/timekeep` at shutdown (`timekeeper store`) and restores it at start. stone's init sets RTC + offset before systemd (`boot/init`; this boot: "clock set to 1797294993 (RTC 4048648 + timekeep offset 1793246345)"). `systemd-timesyncd` syncs from the network after that. The vendor's `time_daemon` stays off (`init.time_daemon_disabled.rc` in the vendor overlay).
- **Offline charging, tested (the user, 2026-12-15):** shut down from the power menu, charger plugged in while off. The user saw the Redmi logo, a logo for a second (the bootloader's; Plymouth's theme here is `text`), then a green battery at 100 %. `boot-modes.log`: `mode=charger … pon=Triggered from CBL (External Power Supply)`. `boot/init` treats it as a normal boot (not recovery); in the Android container, Halium's `init.halium.rc` and the vendor's rc files start `charger`, `vendor.charger` and the charger monitor on the `charger` trigger, and Android's charger draws the battery. phoc never started in that boot, so nothing competed for the display. The power key reached the charger, which shut down (`sys.powerctl='shutdown'`, 46 s into the boot), and the phone then booted normally (`pon=Triggered from Hard Reset`). The battery reported 100 %, Charging, afterwards.
- **Clock after the shutdown and the charger boot:** `stone-init: clock set to 1797318640 (RTC 4072296 + timekeep offset 1793246344)`; `systemd-timesyncd`'s first sync, 33 s into the boot, moved the clock by +1.75 s (the journal's realtime minus monotonic, before and after). No 1970 clock, as stone-ut had with the vendor's `time_daemon`.
- **Second SIM: not checked** (no second SIM card). The image runs single SIM on purpose (item 2: ofono2mm exports every ofono modem at `ModemManager1/Modem/0`, and with both slots on, the empty one was the one ModemManager got; Droidian's `10-binder-dual-sim.conf` is set aside). A second SIM would need ofono2mm to export one ModemManager modem per ofono modem first.

**Item 25, done (2026-12-15):** hotspot, flight mode, offline charging and the clock after shutdown work; wired headsets tested by the user. Not checked: other Bluetooth headsets and the second SIM (no hardware).

## 26. Vulkan

Added 2026-12-14, after item 24's GPU API check found no Vulkan at all. Ubuntu Touch has hardware Vulkan 1.1 by default (UBports' `libvulkan1-hybris`), and the user's Dolphin port (`dolphin-ut`) uses it as its default backend.

**Decision (the user, 2026-12-14):** in this stage. First the vendor's Android driver (`vulkan.adreno.so`) through libhybris' Vulkan, behind Debian's Khronos loader. Then Mesa Turnip system-wide (Vulkan 1.3, and Zink for hardware desktop OpenGL).

**Found:**
- Droidian's libhybris (`droidian/libhybris` `9cfe3f5`) has `hybris/vulkan` (a `libvulkan.so` wrapping the Android driver, with null and Wayland platforms). Its configure builds it only when `vulkan/vulkan.h` is present, and `debian/control` does not build-depend on `libvulkan-dev`, so the package has no Vulkan.
- libhybris' Vulkan library does not load `vulkan.adreno.so` itself. It wraps Android's own Vulkan loader (the system image's `libvulkan.so`), which loads the driver and provides the window system (swapchains on an `ANativeWindow`).
- Baseline: `vulkaninfo` "Found no drivers!".

**Under the Khronos loader, as a driver: does not work.**
- Built from `9cfe3f5` with `libvulkan-dev` present (`checking for vulkan/vulkan.h... yes`): `libvulkan.so.1.2.183`, `libhybris-vulkanplatformcommon.so.1`, `vulkanplatform_wayland.so` and `vulkanplatform_null.so`.
- Tried as an ICD (`VK_DRIVER_FILES`, a manifest in `/opt/stone-vk`): the loader took it through the deprecated interface 0 (warnings LDP_DRIVER_7 and 8), and `vulkaninfo` died with SIGBUS in `vkCreateDevice`, jumping to `0x10aded040410aded`.
- Both loaders keep their dispatch table in the first word of every dispatchable object. The Khronos loader overwrote the Android loader's, and the Android loader then jumped through it.
- Making it a driver would need a shim that wraps every dispatchable handle, or one that drives `vulkan.adreno.so` directly and implements the swapchain on Wayland. Not done.

**As the system `libvulkan.so.1`, as on Ubuntu Touch: works.**
- With libhybris' library first on `LD_LIBRARY_PATH` (no loader in between), `vulkaninfo` showed:
  - instance 1.3.304 with 13 extensions, among them `VK_KHR_surface` and `VK_KHR_wayland_surface`;
  - GPU0 `Adreno (TM) 619`, apiVersion 1.1.128, driver 0.530.0, `DRIVER_ID_QUALCOMM_PROPRIETARY`, conformance 1.2.0.1.
- `vkcube --wsi wayland --c 600`: 600 frames in 5.2 s, startup included (about the panel's 120 Hz).
- **Package:** libhybris rebuilt at `9cfe3f5` with `rootfs/patches/libhybris/0001` (`libvulkan-dev` at build time, and a `libvulkan1-hybris` package that provides, conflicts with and replaces `libvulkan1`). Only it is installed, versioned `+stone1`; the source keeps Droidian's version, so it depends on Droidian's libhybris (`>= 0.0.5.53`). apt's simulation removed only `libvulkan1`; its reverse dependencies are satisfied through `Provides`.
- **Before installing:** every ELF file under `/usr` that links `libvulkan.so.1` (12: libwlroots, GTK 4, WebKit and its processes, GStreamer's Vulkan, libplacebo, vkgears) was checked against the library's exports.
  - GTK 4's `libgtk-4.so.1` imports `vkCreateXlibSurfaceKHR`, which libhybris did not export (no X11 platform). It is linked with `BIND_NOW`, so every GTK 4 app would have failed to load.
  - `0002` exports the Xlib and XCB surface functions as stubs that report the extension missing.
- **Installed as the system `libvulkan.so.1`: phosh did not come back.**
  - apt swapped it for `libvulkan1` cleanly. After the phosh restart, `phosh.service` restarted every 5 s with nothing logged from phoc. The watchdog put `libvulkan1` back after 40 s, and phosh started.
  - `phoc --version` with the library first on `LD_LIBRARY_PATH` dies with SIGSEGV at load, in glibc's malloc (a thread-local access through `tpidr_el0`). It is called from libhybris-common's `runtime_cache_init()` (`legacy_properties/runtime_cache.c:77`), which runs when the library loads. libwlroots links `libvulkan.so.1`, so libhybris-common becomes a dependency loaded at start.
  - A GTK 4 app (`libgtk-4.so.1` also links `libvulkan.so.1`) dies in libhybris-common too, in a `std::set<void*>` insert (`_Rb_tree_decrement`), even though Python loads GTK with `dlopen`.
  - Programs that open the library themselves (`vulkaninfo`, `vkcube`: no `libvulkan.so.1` in `NEEDED`) work.
  - On Ubuntu Touch nothing in the session links `libvulkan.so.1`, which is likely why `libvulkan1-hybris` works there. On Droidian, wlroots, GTK 4, WebKit and GStreamer all do.
  - Not fixed: the phone runs Debian's `libvulkan1` again. Test copies remain in `/opt/stone-vk`, `/opt/stone-vk-direct` and `/opt/stone-vk-dbg` (unstripped libhybris libraries).

**Decision (the user):** Mesa Turnip system-wide now, instead of an opt-in libhybris Vulkan.

**Turnip (Mesa's Vulkan driver for Adreno, built for KGSL):**
- `/dev/kgsl-3d0` is `system:system` 0666, so apps can open the GPU directly.
- dolphin-ut's build (`build-ut/turnip`): Mesa `mesa-26.3.1` (`fec8830e`) with its five patches, among them `0000`. phoc's hwcomposer backend renders with the vendor's EGL, which cannot import dma-bufs, so it offers no `zwp_linux_dmabuf_v1`. `0000` presents through libhybris' `android_wlegl` instead: gralloc buffers allocated by the compositor, which Turnip blits into. Written for "phoc on Droidian"; no libhybris on the client side.
- As a driver under Debian's loader (`VK_DRIVER_FILES`): "Turnip Adreno (TM) 619", apiVersion 1.3.363, Mesa 26.3.1, `DRIVER_ID_MESA_TURNIP`, conformance 1.4.6.1.
- `vkcube --wsi wayland --c 600`: 600 frames in 5.26 s, startup included (about 120 Hz).
- GTK 4's Vulkan renderer runs on it: 110 fps on the test window, against 114 for its GL renderer.
- phoc and GTK 4 keep Debian's `libvulkan.so.1`; only programs that create a Vulkan instance load Turnip.
- (With windows hidden behind the overview after a phosh restart, both `vkcube` and the GTK control window got no frames; on the home screen both ran.)
- **Package:** `rootfs/packages/mesa-vulkan-turnip-kgsl/`.
  - `prepare.sh` assembles the source from a Mesa checkout at `fec8830e` with `patches/` (dolphin-ut's), and the wayland-protocols 1.50 tarball (sha256 checked; Mesa 26.3 needs 1.49, Droidian has 1.44; built into a private prefix during the build, nothing ships).
  - Turnip only, with dolphin-ut's Mesa options (`-Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl`, Wayland only, no GL, no LLVM).
  - Installed as `libvulkan_turnip_kgsl.so` with Mesa's generated manifest as `/usr/share/vulkan/icd.d/turnip_kgsl_icd.aarch64.json`, so nothing clashes with Debian's `mesa-vulkan-drivers` (Turnip for the mainline msm driver).
- **Installed** (`mesa-vulkan-turnip-kgsl` 26.3.1-1~stone1; apt added only it): with no environment set, `vulkaninfo` finds "Turnip Adreno (TM) 619", apiVersion 1.3.363, conformance 1.4.6.1. `vkcube --wsi wayland --c 600` took 5.26 s.
- **Item 26, done:** apps get hardware Vulkan 1.3 through Debian's loader, with phoc and GTK 4 untouched.
**Zink (hardware desktop OpenGL on Turnip, 2026-12-14):**
- Debian's Mesa 25.0.7 already has Zink (`zink_dri.so`, with Kopper, its Vulkan presentation).
- glvnd picks libhybris' EGL first, which offers only OpenGL ES, so the app is pointed at Mesa's vendor file (`__EGL_VENDOR_LIBRARY_FILENAMES=…/50_mesa.json`).
- With `MESA_LOADER_DRIVER_OVERRIDE=zink` alone, Mesa's Wayland EGL still gave llvmpipe. phoc offers no linux-dmabuf, so Mesa's Wayland EGL takes its software path, where Gallium picks the driver from `GALLIUM_DRIVER`.
- With `GALLIUM_DRIVER=zink` as well, `eglinfo -p wayland` shows "zink Vulkan 1.3(Turnip Adreno (TM) 619 (MESA_TURNIP))": OpenGL **4.6** core and compatibility, GLSL 4.60, and GLES 3.2.
- **Presenting:** `eglgears_wayland` (desktop GL) ran with the display committing 119.5 frames a second. Zink presents through Turnip's Wayland swapchain, so `0000`'s `android_wlegl` path carries it.
- **X11 (GLX through Xwayland): none at first.** `glxinfo` said "couldn't find RGB GLX visual or fbconfig": Turnip was built for Wayland only, so Kopper had no X11 surface. Done in item 27.
- **`usr/bin/zink-run PROGRAM`** sets the three variables for one program. Set session-wide, they would move every GLES program (phosh, GTK) from the vendor driver onto Zink; not tried.

- **Left open:**
  - GTK 4's Vulkan renderer for heavy apps such as Software (item 24).
  - The test copies in `/opt/stone-vk*` and `/opt/stone-turnip`.
  - (Zink and Turnip for X11 programs: item 27.)

## 27. X11 programs on the GPU (Turnip and Zink through Xwayland)

Added 2026-12-14 (the user: "Add X11 support to Turnip and Zink"), with two documents from the user's UTDeck work as the starting point: `x11-with-the-gpu.md` (UTDeck, Mesa's side) and `stage6-port-items-for-giuliac-ut.md` (P7, the port's Xwayland).

**Found:**
- Droidian's Xwayland is Debian's `2:24.1.6-1`, started by phoc on demand (`Xwayland :0 -rootless -core -terminate 10 … -wm`). Its glamor (X11 drawing on the GPU) needs GBM with `wl_drm` or linux-dmabuf v4, which phoc lacks: "Xwayland glamor: GBM Wayland interfaces not available", "falling back to sw". So it draws on the CPU and offers **no DRI3**, the extension through which Mesa hands its GPU buffers to the X server. Mesa's X11 swapchain refuses to present without it, except through the CPU (`MESA_VK_WSI_DEBUG=sw`).
- Turnip (item 26) was built for Wayland only: no `VK_KHR_xcb_surface`, so Zink's Kopper had no X11 surface either.
- The kernel (5.4) has no `/dev/dma_heap`; it has ION (`/dev/ion`, mode 664). Turnip already falls back to ION for its shareable buffers (`tu_knl_kgsl.cc`).
- **Gralloc's row length**, measured through libhybris for every width from 1 to 3000 (BGRA_8888 and RGBX_8888): the width padded to 64 pixels, plus 256 when that is a multiple of 512. The same rule as UTDeck's Adreno 750, so UTDeck's Mesa patch 0017 holds here unchanged.
- phoc (Droidian's `98211ea`) gives `wlr_render_pass_add_texture` no blend mode, and wlroots' android renderer treats libhybris' "RGBA" and "external" buffers alike as having alpha. So every X11 window is blended by the alpha the driver samples, and a surface's opaque region changes nothing.

**Xwayland with a glamor backend for libhybris** (`rootfs/patches/xwayland/`, `xwayland 2:24.1.6-1+stone1`):
- 0001 is giuliac-ut's (GLES border clamp through the EXT extension or GLES 3.2). 0002 ports giuliac-ut's hybris backend (written for Xwayland 23.2.6) to 24.1, which removed the backend table it plugged into. The backend is chosen when the compositor offers `android_wlegl` but neither `wl_drm` nor linux-dmabuf v4. The GBM backend's entry points then hand over to it: window buffers, `wl_buffer`s, the DRI3 helpers, sync files and explicit sync points. A hybris pixmap is not GBM's `struct xwl_pixmap`.
- Window and shared pixmaps are gralloc buffers (`eglHybrisCreateNativeBuffer`), drawn by glamor through an EGLImage and sent to phoc as `android_wlegl` buffers.
- DRI3 1.2, LINEAR only. `PixmapFromBuffers` wraps a client's dma-buf in a gralloc handle, taking the handle's other parts from a gralloc template, and refuses any pitch but gralloc's. `DRI3Open` fails on purpose, so Mesa assumes the same GPU.
- **No implicit sync, no flips:** android_wlegl carries no fence and KGSL attaches none. Xwayland waits for glamor (`glamor_finish`) before each commit, and every frame is one GPU copy into the window buffer.
- **Opaque windows:** giuliac-ut's fix (its `xwayland-0003`, RGBX_8888 window buffers) does not work on 24.1. 24.1 swaps the window buffers into the windows, so programs upload into them, and this driver takes no `glTexSubImage2D` into an RGBX_8888 buffer in any byte order. With it, `glxgears` logged "pixel buffer format is not compatible with level format" for every frame. Instead the buffers stay BGRA_8888, and a depth-24 window's buffer gets alpha 1 on the GPU right before each commit: a clear with only alpha in the colour mask. X11 leaves a depth-24 drawable's alpha byte undefined.
- **`EGL_PLATFORM`:** phoc runs with `EGL_PLATFORM=hwcomposer` and Xwayland inherits it. libhybris would then drive the display beside phoc. The backend switches `hwcomposer` and `fbdev` to libhybris' `null` platform before Xwayland's first EGL call; it needs no window system. Tested: "glamor hybris: EGL_PLATFORM hwcomposer -> null", phosh unaffected.
- A test pitfall: the session's `LD_PRELOAD` contains Droidian's `libgtk6216workaround.so`, which overrides `epoxy_has_gl_extension`. Under it glamor failed with "GL_EXT_texture_format_BGRA8888 required" although the driver lists it. phoc's environment has no `LD_PRELOAD`, so its Xwayland is not affected; tests run with `env -u LD_PRELOAD`.

**Turnip with X11** (`mesa-vulkan-turnip-kgsl 26.3.1-1~stone2`):
- `-Dplatforms=wayland,x11 -Dxlib-lease=disabled`, and UTDeck's patches:
  - 0009: wait for each frame on the present thread before it goes to Xwayland, as KGSL has no implicit sync;
  - 0011: dma-buf swapchain images without libdrm;
  - 0013: a swapchain smaller than its window (`UTDECK_X11_ANY_EXTENT=1`), and a log line per swapchain;
  - 0017: X11 images with the gralloc row length. Adapted: it adds the two `wsi_image_info` fields UTDeck's 0012 would add; 0012 changes the Wayland path and is not carried.
- The first build had `VK_KHR_xcb_surface` but no DRI3 in it (no `xcb_dri3` import): a KGSL-only Turnip turns `system_has_kms_drm` off, and Mesa gives the pseudo-drm platform (which builds the X11 swapchain's DRI3 path) only to builds with Zink. Ours, 0019, gives it to a Vulkan-only KGSL Turnip too (meson `Platform: pseudo-drm`, 23 `xcb_dri3`/`xcb_present` imports).
- Zink stays Debian's (Mesa 25.0.7): its GLX is a full DRM build and picks Zink with Kopper by itself when `DRI3Open` gives no device.

**Tested** (on a rootful test Xwayland first, then on phoc's `:0` after a phosh restart, with a rollback watchdog; X11 clients run with `env -u LD_PRELOAD`):
- Server: extensions include DRI3, Present and GLX; "GLX: Initialized glamor GL provider"; 35 KGSL mappings in phoc's Xwayland. No refusals, no glamor errors, no GPU faults.
- `vkcube --wsi xcb` (Turnip, DRI3): 600 frames in 5.13 s, about 117 fps at the 120 Hz panel, in a 500x500 window (a width where the driver adds 256 pixels to the row: accepted).
- `glxinfo -B`: direct rendering, "zink Vulkan 1.3(Turnip Adreno (TM) 619 (MESA_TURNIP))", OpenGL 4.6 core, accelerated, with no environment set. `glxgears`: 580-600 fps on the test server, 283 on `:0`.
- EGL on X11: glvnd gives it to libhybris (its own X11 platform, GLES). Through `zink-run`, `eglinfo -p x11` shows Zink with OpenGL 4.6 core and compatibility, and `es2gears_x11` runs at about 950 fps (no vsync).
- `es2gears_x11` crashed under both vendors, in `wl_proxy_*`: the session's `EGL_PLATFORM=wayland` made both take its X11 display for a Wayland one. `zink-run` now unsets `EGL_PLATFORM`, and Mesa tells the two apart. Zink on Wayland is unchanged (`es2gears_wayland` 119.6 fps).
- Software (CPU) rendering into the new server: `LIBGL_ALWAYS_SOFTWARE=1 glxgears` 273-300 fps (143-156 with the RGBX buffers, whose uploads failed).
- On `:0` right after the phosh restart, at the lock screen, `vkcube` (FIFO) got no frames, as Wayland windows did behind the overview (item 26).
- On `:0`, unlocked on the home screen: `vkcube --wsi xcb --c 1200` in 10.28 s (about 117 fps), swapchain 360x753 (phosh's scale 3: rootless Xwayland draws at the logical size and phoc scales the window up). **The user saw the cube in the right colours on a solid background, the wallpaper not showing through** (vkcube clears with alpha 0.2), so the depth-24 alpha fix works. phoc's X window manager logged three BadWindow errors as the window closed (properties of a window already gone; harmless).

**Installed:** `xwayland 2:24.1.6-1+stone1` and `mesa-vulkan-turnip-kgsl 26.3.1-1~stone2` (apt's simulation: one package upgraded each, nothing removed), pinned in `50-stone-next`. Debian's package is kept in `/root/xwl-orig/` for a rollback.

**Item 27, done (2026-12-14):** X11 programs get Vulkan (Turnip) and OpenGL 4.6 (Zink, GLX by itself, EGL through `zink-run`) on the GPU through phoc's Xwayland.

**Left open:**
- X11 windows are drawn at phosh's logical size and scaled up by phoc (scale 3), so they look softer than Wayland ones.
- Flips (no copy for a fullscreen game) would need implicit or explicit sync in Xwayland's sense.
- Session-wide, X11 programs inherit `EGL_PLATFORM=wayland` and `LD_PRELOAD` from the session; those that call `eglGetDisplay()` with an X11 display need `zink-run` or an unset `EGL_PLATFORM`.

## 28. Zero-copy paths

Added 2026-12-15 (the user: "Now we dive in the zero-copy path"), with UTDeck's `graphics-paths.md` as the starting point. Its two changes that apply here:
- **A**: on Wayland, Turnip draws straight into phoc's `android_wlegl` gralloc buffers, instead of drawing into a private image and copying (UTDeck's Mesa 0012, made the default there, and 0018).
- **C**: on X11, opaque windows flipped, with no copy.

UTDeck measured A on the Adreno 750 as never slower, with 54-70 MB less GPU memory per game.

**A, built** (`mesa-vulkan-turnip-kgsl 26.3.1-1~stone3`, installed and pinned):
- UTDeck's 0012 and 0018 added. 0017 is now UTDeck's own, as 0012 brings the fields it uses.
- Direct is the default. `UTDECK_WLEGL_DIRECT=0` keeps the copy, and Mesa logs which path each swapchain takes.
- Correct on phoc: "drawing straight into the compositor's buffers". 0018 made a 753-row window's buffers 756 rows tall for Turnip's layout, and a 2259-row one 2260. No GPU fault; the frame rate held everywhere.

**Measured** (alternating runs of 12-15 s; the GPU's busy share from KGSL's `gpubusy`, whole GPU including phoc; the same `~stone3` binary both ways; `tools/stone-gpumeasure.py`):

| Workload | Copy | Direct | Frame rate |
|---|---|---|---|
| GTK 4's Vulkan renderer, 1080x2259 (frame test) | 25.3-25.4 % at 287 MHz | **8.2-9.3 %** | 114 → 118 fps, p90 9.0 → 8.44 ms |
| `vkcube --wsi wayland`, 360x753 | 47.8-48.7 % at 700 MHz | 58.2-62.3 % | 117 both |
| `es2gears_wayland` through Zink, 360x753 | 38.9-39.0 % | 59.1-59.3 % | 119.5 both |

- **Why small 3D windows cost more:** those passes have fewer than 5 draws, and Turnip's autotune then does not tune: it draws them straight to memory ("sysmem"), its safe default. With the copy, the target is Turnip's compressed (UBWC) private image; with the direct path, a linear one, so every pixel drawn costs full memory traffic. With `TU_DEBUG=gmem` (tile memory forced) the direct path cost 46 % for vkcube and 39 % for es2gears, as much as the copy or less. With `TU_DEBUG=sysmem` the copy path rose to 59 %.
- **Why GTK gains:** at full resolution (1080x2259, scale 3) the copy itself is the big cost (about 10 MB read and written per frame at 118 fps).
- **A rule tried and dropped:** tile memory for any pass drawing into a linear colour image. It did not reach vkcube (an earlier check sends its pass to memory: "too many tiles and no hardware binning"), and it made GTK (12.7 %) and X11 vkcube (64 %) worse. Not kept.
- Today GTK runs on GL (`GSK_RENDERER=gl`, through libhybris, not Turnip), so the GTK row matters only for apps on GTK's Vulkan renderer, and for full-screen Vulkan programs whose last pass alone draws into the swapchain image (DXVK, emulators).

**C, X11 flips (2026-12-15):**
- **phoc** (`rootfs/patches/phoc/0001`, `phoc …+stone1`): a surface whose opaque region covers all of it is drawn without blending (`WLR_RENDER_BLEND_MODE_NONE`) when nothing fades it. wlroots then disables blending; the sampled alpha still goes into phoc's output buffer, and the hardware composer showed it correctly (it does not use the client target's alpha).
- **Xwayland** (`rootfs/patches/xwayland/0003`, `xwayland 2:24.1.6-1+stone2`), after giuliac-ut's `xwayland-0004`: each rootless depth-24 window gets an opaque region of its whole surface (24.1's surface window, with its border), set before each attach and sent again only when the size changes, and taken back if the surface window changes to one with alpha. Present may flip with the hybris backend: it has no implicit or explicit sync, but the buffers it flips are DRI3 buffers whose client waited for its drawing (Mesa's 0009).
- The window buffers' alpha clear (item 27) stays: it keeps X11 windows opaque on a compositor that ignores the region.
- **Installed** (apt's simulation: two packages upgraded, nothing removed; pinned), with a phosh restart under a watchdog that would have put Droidian's phoc and Xwayland `+stone1` back. The session came back.
- **Counted** with `tools/stone-presentwatch.py` (Present's CompleteNotify modes on every top-level X11 window, read only): `vkcube --wsi xcb` on `:0`, **1679 of 1679 presentations flipped**, none copied (Xwayland `+stone1`: 567 of 567 copied). GPU busy 45.2 %, against 48.8-49.0 % with the copy, for a 360x753 window; a full-screen window saves a full-size copy per frame.
- **Seen (the user):** the cube in the right colours, a solid background (vkcube's own buffer, alpha 0.2, now on screen unblended), no tearing.
- A flip needs a client buffer the window's size; a smaller swapchain (`UTDECK_X11_ANY_EXTENT=1`, 0013) is still copied.

## 29. mobile-power-saver froze the session with the screen on

Found 2026-12-15 during dolphin-ut's Linux port (`dolphin-ut/docs/linux-mobile/stage6-input.md`): twice, with the screen on and the phone unlocked, about 43 of the session's cgroups were frozen. The second time, a running Dolphin was frozen on its Controllers page, and Phosh could not close it (a frozen app cannot answer the close request). Among the others: squeekboard, the desktop portals, PipeWire, the AT-SPI bus, gnome-settings-daemon's plugins, mtp-server. The CPU governors were on `powersave`.

**Cause** (mobile-power-saver 0.9.7, `droidian/mobile-power-saver` `fea391c`; unchanged in 0.9.10):
- The user daemon's `StopDozing` handler (`user/bus.c`) calls `dozing_stop()` and then `dozing_start()`, unconditionally.
- `dozing_start()` freezes the apps and services 30 s later (`DOZING_PRE_SLEEP`).
- `headphone-manager` calls `StopDozing` when a Bluetooth device connects. With the screen on, dozing isn't running, so the call started it.

The journal:

| Time | Event |
| --- | --- |
| 16:45:59 | A Bluetooth gamepad connects ("Connected bluetooth device") |
| 16:46:00 | Three stop/start pairs ("Unfreezing services", "Unfreezing apps", three times) |
| 16:46:31 | "Freezing apps", "Freezing services", governors to `powersave`, screen on |
| 17:00:58 | The same after another Bluetooth event |
| 17:01:28 | The freeze that held Dolphin |

Nothing thawed it until logind's `IdleHint` changed again (the screen off and on).

**Fix:** `rootfs/patches/mobile-power-saver/0002-…`, mobile-power-saver +stone2.
- Dozing tracks whether it runs (`dozing_start()` to `dozing_stop()`, `dozing_is_active()`), and `StopDozing` outside it only logs "StopDozing: not dozing (screen on), nothing to restart".
- A second `dozing_start()` without a stop (two screen-off signals) now stops first, so the apps frozen from the old list are thawed before the list is replaced. Before, it overwrote the list, and those apps were never thawed.

**Installed** on the phone with the packages' pin moved to +stone2, the user service restarted, `rootfs/stone-debs.lock` and `debs-stone/` updated.

**Test:**
- `busctl call --system org.adishatz.Mps /org/adishatz/Mps org.adishatz.Mps StopDozing` with the screen on logged the new line.
- 36 s later nothing was frozen and the governors were still `schedutil`.
- The screen-off path is unchanged.

**Thawing by hand:** writing 0 to each frozen `cgroup.freeze` (`cgroup.events` `frozen 1`) under `user@32011.service` and `system.slice`, then setting the governors back to `schedutil`. Or turn the screen off and on.

## 30. Android apps (Waydroid, with Andromeda's features)

Full notes: `docs/android-apps.md`.

**Decided (2026-12-15):**
- No FuriLabs Andromeda images: they are Android 13 (older than stone's Android 14 vendor), prebuilt with no source, and their security patch level is from April 2025.
- Our own Android 16 image instead, from giuliac-ut's Waydroid tree (LineageOS 23.2). That tree already carries the VNDK v34 libraries an Android 14 vendor needs.
- Andromeda's host side, which mostly does not depend on the Android version.

**Test (2026-12-15):** giuliac's images with Droidian's Waydroid 1.5.4. Six fixes by hand:
- `HALIUM_14` and binderfs `anbox-*` devices;
- the vendor allocator run in the container, since the Android 16 image cannot reach the host's HIDL services;
- the host's `/dev/binder` mounted;
- the `CHECKSUM` rule made optional;
- a tmpfs at `/metadata` for aconfig;
- service manager protocol `aidl6`.

What worked:
- Android 16 booted to the setup wizard, and touch works.
- SurfaceFlinger renders on the Adreno 619 driver, at 1080x2259 and 120 Hz.
- The vibrator, sound, network and 9 sensors work.
- Codec2 allocates through ION.

Left out: IR, Codec2 hardware codecs, GNSS. Found on the way:
- Android 16 calls `epoll_pwait2` (Linux 5.11), which our 5.4 kernel lacks.
- Waydroid's "Missing DMA-BUF support" notification is cosmetic here.

The test ended with Waydroid purged; its state is in `/root/wd-test-20261215/`, and the logs are in `phone-logs/waydroid-20261215/`.

**Built and working (2026-12-16):** stone's own Android 16 image and Andromeda's host side, in the image build (`rootfs/stone-debs.lock`). Details in `docs/android-apps.md`.

- **The image:** `tools/waydroid/build.sh`, packaged as `andromeda-images-stone` +stone3:
  - Waydroid's Android 13 HIDL host lookup ported, so the allocator and IR come from the host;
  - the `epoll_pwait2` fallback, the tmpfs on `/metadata`, the DMA-BUF notice;
  - two hwcomposer fixes for phosh (a closed app's window re-created; a calibration window mapped at every start).
- **Andromeda** +stone6 (21 patches in `rootfs/patches/andromeda/`) and `andromedafs`, with `andromeda-init.service` for the first boot.
- **mobile-power-saver** no longer freezes Andromeda's services: a frozen `waydroid-sensord` stopped Android's boot.
- **Working:** apps from the app drawer in windows of their own, notifications, sensors, vibrator, IR service, GPU, sound, network.
- **Left:** location, hardware codecs, camera, clipboard and shared folder, suspend and battery with Android running, and a toggle for `~/.android_enable` (autostart stays off in the image).
- **Background cost (later the same day):**
  - the notification server reads notifications when Android's event log has a notification entry, instead of every 3 s;
  - the statechange server spun on a missing `propwatch`, so stone's image now has one;
  - Andromeda +stone7, images +stone4: with Android idle, 0.34 s of CPU per 2 minutes for both servers, down from about 15% of a core.
  - Also found: bluebinder spinning after mobile-power-saver's Bluetooth power saving (the open Bluetooth switch item above).
- **FuriLabs' other Android tools (same day):**
  - Settings' Android panel, in Droidian's gnome-control-center 48.2 +stone1;
  - phosh's Android tile;
  - Android apps in GNOME Software (`store-provider`, `gnome-software-plugin-android`);
  - MinimalHome in place of Trebuchet (images +stone5).
  - Android is started and stopped through `andromeda-session.service`, and autostart through `andromeda-autostart.service` (Andromeda +stone9).
  - Autostart stays off. Details in `docs/android-apps.md`.
  - Found: with the screen off, stopping or starting Android takes minutes (mobile-power-saver's RCU setting, item 15).
- **The rest of Andromeda's features (same evening):**
  - Location: the GNSS bridge fed by geoclue.
  - Hardware video codecs: Qualcomm's Codec2 store run in the container.
  - Camera: the host's provider.
  - Shared folder: fixed to hide the home's hidden files, and the loop it made.
  - Clipboard: wired.
  - `python3-gbinder` 1.3.1.
  - Andromeda +stone11 and images +stone10.
  - Fixes for starting Android with the screen off.
  - Still to check on screen: clipboard, location fixes, video playback and recording, the camera taking turns with the host's, and standby drain with Android running.
- **After a desktop session restart (item 31):** Android could not start again, because the old container kept running. Fixed in Andromeda +stone12 (`docs/android-apps.md`).

## 31. Screenshots

Reported 2026-12-16: the power menu's Screenshot saved a picture of the power menu, and there was no key combination for a screenshot, as Android's power + volume down.

**Three causes:**
- **The copy came from a stale buffer** (wlroots). The hwcomposer backend swaps the output's EGL surface inside its commit, and `wlr_screencopy_v1` copied in the commit event that follows. Reading the surface then read its next back buffer, which holds a frame from a few swaps ago. So a screenshot showed what was on screen a moment earlier: the power menu just closed, or the Screenshot button still pressed. Whether it did depended on how many frames had been drawn since, so it came and went.
- **The power menu asked for the screenshot as it closed it** (phosh 0.49, still in 0.50): it destroyed the menu and requested the copy in the same call.
- **One failed screenshot stopped all later ones** (phosh, still in 0.50). Copying fails with the screen blank, and the failed screenshot's state was never freed. Every later screenshot was then refused as "already in progress" until phosh restarted.

**Fixes:**
- wlroots +stone2 (`rootfs/patches/wlroots/0002-…`): with the Android renderer, screencopy copies in the output's precommit, when the frame has been drawn but not swapped.
- phosh +stone1 (`rootfs/patches/phosh/`):
  - 0001: the power menu takes its screenshot 500 ms after closing, as Android's global actions do.
  - 0002: power + volume down takes a screenshot. Either key can come first; the second has to come within the power button's long press (1 s). The power press is then dropped, so it neither opens the power menu nor blanks the screen. Volume down doesn't change the volume while power is held. Pressed first, it lowers the volume one step (its own press), but its key repeat stops.
  - 0003: a failed screenshot is freed.
- On this phone volume down is on the PMIC (`qpnp_pon`, event0, with power); volume up is `gpio-keys`.
- Screenshots go to `~/Pictures/Screenshots` and to the clipboard, as before.

**Tests** (keys and taps injected into `/dev/input/event0` and the touchscreen):
- Power menu → Screenshot: 13 runs after the fixes, every picture without the menu. Before, a picture with the menu, as in the report.
- Power, then volume down: a screenshot; volume, screen and power menu unchanged.
- Volume down, then power: a screenshot, and the volume one step lower (four steps before the repeat fix).
- Volume down alone still lowers the volume. Power alone still blanks the screen, and a long press still opens the menu.
- With the screen blank, the combination wakes it and saves a screenshot. A D-Bus screenshot with the screen blank fails, and the next one works.

**Install note:** phosh runs under gnome-session. Killing it ends the whole session (`mobi.phosh.Shell.service` triggers `gnome-session-shutdown.target`), and open apps go with it. To load a new phosh or wlroots, restart the session with `systemctl restart phosh.service`.

## 32. Android video, camera preview, and sound after a compositor restart

Reported 2026-12-16 while testing Andromeda:
1. Android's Camera (Aperture) opened without a picture.
2. NewPipe played sound, but the video area showed phosh's wallpaper.
3. A few minutes into the video, a "hard crash"; afterwards the default output and input were the null sink and source.

**The crash** was phoc: a segfault at 16:09:02 (`phosh.service: Main process exited, code=killed, status=11/SEGV`), which took down the session. No core dump was kept, because phoc's soft core limit is 0. The likely load behind it is the buffer churn described below (a new gralloc import in phoc for every layer of every frame), but that is not confirmed. Core dumps were turned on for the running phoc for further tests (`prlimit`, `core_pattern` `/var/crash/core.%e.%p.%t`; not in the image).

**Camera: the provider aborted on open** (the item 12 case, made common by Andromeda).
- CamX takes a handle to the composer's `DisplayConfig` when the camera provider starts. It calls `SetCameraLaunchStatus` on that handle at every camera open.
- `android-service@hwcomposer` is bound to `phosh.service`, so the composer restarts with every session restart and at boot. The next camera open after that aborts the provider ("Failed HIDL return status not checked").
- Andromeda's camera service then lost the provider for good. The provider restarts on the host, but Android finds host providers only when its camera service starts, so it reported 0 cameras until Android was restarted.
- **Fix:** `stone-camera-provider-refresh.service`, pulled in by the composer's unit (`android-service@hwcomposer.service.d/30-stone-camera-provider.conf`) each time it starts. `usr/lib/stone/camera-provider-refresh.sh`:
  - waits for the composer;
  - restarts `vendor.camera-provider-2-4` in the Halium container;
  - waits until `lshal` shows the new provider registered (`legacy/0`, about 5 s);
  - restarts Android's `cameraserver` if Andromeda's container is running.
- Seen on the phone: after each of three session restarts, Android listed both cameras. Aperture's preview and photo worked, droidian-camera's preview worked after it, and Aperture streamed again after that.

**Video: the SurfaceView's layer was dropped** (Waydroid's hwcomposer, multi-window mode).
- Layers are put on a window by their name. WindowStateAnimator prefixes an app window's layers with `TID:<task>#`.
- On Android 16, a SurfaceView's layer is named `<hash> SurfaceView[<package>/<activity>](BLAST)`, with no prefix, so it was dropped. phoc never received a single video buffer (checked with gdb on `android_wlegl_create_buffer`). Through the hole the app leaves for the video, the wallpaper showed.
- **Fix:** images `hardware_waydroid/0004`: a `SurfaceView[...]` layer goes on the card of the task whose layer in the same frame names that package and activity, below the window's layer.

**Video then black, and Android windows green and pink** (Qualcomm's driver under wlroots).
- wlroots draws every `android_wlegl` buffer as an external texture, with one GL program.
- With a YUV video buffer among them, the driver applied the YUV colour conversion to the RGBA buffers drawn with that program: dark grey `#212121` came out as (0, 91, 0). The video came out black. Settings, with no video, kept normal colours.
- **Fix:** wlroots +stone3 (`rootfs/patches/wlroots/0003-…`): YUV buffers, which libhybris reports as `EGL_TEXTURE_EXTERNAL_WL`, get a program of their own, linked from the same source.
- Seen on the phone: NewPipe plays Big Buck Bunny with the right colours at about 60 fps (SurfaceFlinger counted 606 frames in 10 s), from `c2.qti.avc.decoder` in NV12 (VENUS layout, `0x7FA30C04`). Its window is normal around the video. While playing, phoc uses about 18% of a core.

**A wl_buffer for every layer of every frame** (Waydroid's hwcomposer).
- Each `HWC_GEOMETRY_CHANGED` emptied the buffer map. Android 16's SurfaceFlinger sets that flag on most frames (Waydroid's own comment says so).
- So every layer got a new `wl_buffer`, and phoc a new gralloc import, each frame: 228 imports of NewPipe's window in 3 s, about 76 a second.
- **Fix:** images `hardware_waydroid/0005`:
  - the map is kept across geometry changes;
  - a cached buffer is reused only while its handle has the same metadata and the same allocation (the device and inode of its first fd), since a new buffer can come back at a freed handle's address;
  - buffers not presented for 240 frames are dropped.
- Seen on the phone: the hwcomposer's "300 wl_buffers created" line did not come back during a video.

**Sound: the null sink as the default after the compositor went down.**
- PulseAudio loads its X11 modules from `start-pulseaudio-x11` (XDG autostart). When Xwayland ends with phoc, Xlib's I/O error handler ends PulseAudio, and systemd starts it again at once.
- The desktop session also stops and starts the user's session bus (`dbus.service`).
- The new PulseAudio had connected to the old bus. Every card reservation then failed ("Failed to acquire reservation lock on device 'Audio0': Input/output error"), so the built-in card's HiFi profile was active but had no sink or source. Only the null sink and source were left, and they became the defaults. This happened at four of the day's session restarts (15:37, 15:48, 16:09 and 16:41) and at none of the other starts. `call-audio-router.py`'s speaker fallback, written earlier for the same symptom without knowing its cause, then loads a plain `sink.speaker` (output only: no microphone, no call routes), which is what the user picked in Settings.
- **Fixes:**
  - `setup-stone.sh` diverts `/etc/xdg/autostart/pulseaudio.desktop` (`dpkg-divert --local --rename`), so the X11 modules are never loaded. The phone needs none of them: the X11 bell, the server address on the root window, X session management.
  - `pulseaudio.service.d/zz-stone-dbus.conf`: `PartOf=` and `After=dbus.service`, so PulseAudio stops with the bus, and `pulseaudio.socket` starts it again on the new one.
  - `pulseaudio.service.d/zz-stone-card-check.conf` runs `usr/lib/stone/pulse-card-check.sh` after start. If the built-in card has no sink, it loads the profile again and makes `sink.primary` and `source.primary` the defaults.
- Seen on the phone: two session restarts in a row each brought PulseAudio back on the new bus, with `sink.primary` as the default and no X11 modules.

**Installed** on the phone:
- wlroots +stone3 and andromeda-images-stone +stone11 (`rootfs/stone-debs.lock`). The hwcomposer was tried first from Andromeda's overlay (`tools/waydroid/build.sh module hwcomposer.waydroid`); after the image went in, the overlay copy was removed. NewPipe's video plays from the image's own hwcomposer.
- The camera refresh unit, the PulseAudio drop-ins and the autostart diversion.
- A fresh image gets the overlay files and the diversion from `setup-stone.sh`.

**Still open:**
- Why phoc crashed. Its core dumps are on for the running process.
- Android's session still ends with every desktop session restart, as found under item 31; the next app launch starts it again.

## 33. Android's camera preview and portrait videos upside down

Reported 2026-12-16: in Aperture, the viewfinder and recorded videos were upside down; photos were the right way up.

**What the files say:**
- The recording is right. It is 1920×1080 with a rotation of 90° (ffprobe `rotation=-90`, what a portrait recording from the rear camera has). A frame turned as the file says matches the user's photo from the same minute upright (correlation 0.44, against 0.06 for the photo turned over).
- The photo's pixels are upright (3000×4000, no EXIF orientation): the camera HAL turns JPEGs itself.
- So only the display was wrong. Both the preview and the playback of a recording go to the compositor as their own layer, with the turn left to it: Aperture's preview is a SurfaceView named after its window (`TID:<n>#…CameraLauncher(BLAST)`, `bufferTransform=ROT_90`, composition `DEVICE`).

**Cause, phoc:**
- `render_texture` drew a surface with its buffer transform as is.
- `wl_surface.set_buffer_transform` gives the transform the client already applied, and the compositor applies the inverse. `wlr_scene` does (`wlr_output_transform_invert`), and so does phoc's own `phoc_renderer_render_view_to_buffer_android`.
- The two are the same for 0° and 180°, but 90° and 270° swap, so a quarter-turned buffer came out turned the wrong way: 180° off.

**How it was found:**
- Waydroid's hwcomposer maps Android's `ROT_90` to Wayland's 90, which matches the protocol.
- Swapping 90 and 270 there, as a test (`tools/waydroid/build.sh module hwcomposer.waydroid`, run from Andromeda's overlay), turned the viewfinder over. Two screen captures taken back to back without moving the phone were 180° apart (correlation 0.49 turned, −0.21 as is).
- Comparing the viewfinder with a photo did not work as a check: a photo's orientation follows the accelerometer, and so depends on how the phone is lying.

**Fix:** phoc +stone2 (`rootfs/patches/phoc/0002-…`), the inverse as in `wlr_scene`. The hwcomposer keeps Waydroid's mapping; the test swap was dropped and the images are unchanged (+stone11). The fix is the same as the tested swap for 90° and 270°; mirrored transforms are their own inverse.

**Installed** on the phone with the pin moved to +stone2; Aperture streams.

**Not yet checked by the user:** the viewfinder and a recording's playback the right way up, on both cameras.
