# Installation guide

*[En español](GUIA.md)*

> **1.2 is a clean install and erases what is on the tablet.** If you already have WINSOC, [read this first](#if-you-already-have-winsoc).

Time: about 2 hours, mostly waiting. Read the whole guide once before you start.

## Before you start

**You need:**
- An **SM-X200 with 4 GB of RAM**. Check it in Settings > About tablet and Device care > Memory.
- A PC with Windows 10 or 11 and about **25 GB free**.
- A **USB data cable**, plugged straight into the PC, no hub.
- The battery at **50 % or more**.

**Download:**
1. The **[WINSOC zip](https://github.com/Lorito777/winsoc/releases/latest)**. Extract all of it.
2. The **official SM-X200 firmware**, from **[SamFW](https://samfw.com/firmware/SM-X200)**: pick your region and download version `X200XXS6DYG6`. We tested the Colombian one (**[COO](https://samfw.com/firmware/SM-X200/COO)**), but you don't need that region: what matters is the version. The Chinese one (`X200ZCS...`) is different and has not been tested. Extract the zip. Keep it: you also need it to go back to Android. If SamFW is down, [Bifrost](https://github.com/zacharee/Bifrost) downloads it from Samsung's servers.
3. The **[Samsung USB drivers](https://developer.samsung.com/galaxy/others/android-usb-driver-for-windows)**, from Samsung, and **Odin** for Windows. You don't need a special or patched version. Samsung never released Odin to the public, so there is no official page: get it from a source you trust.
4. The **[Windows 11 ISO for ARM64](https://www.microsoft.com/software-download/windows11arm64)**, from Microsoft. The normal one (x64) will not work.

**Back up everything** on the tablet. It will be erased.

---

## Step 1. Unlock the bootloader

> This wipes the tablet and trips Knox forever.

1. Settings > About tablet > Software information: tap "Build number" **7 times**.
2. Settings > Developer options: turn on **OEM unlocking**. If it is missing, connect to the internet and check again after a few days.
3. Turn the tablet off. Hold **Vol+ and Vol-** together and plug in the cable to the PC.
4. On the warning screen, **hold Vol+** until it asks, and confirm the unlock.
5. When Android boots, connect it to the internet, go back to Developer options and check that **OEM unlocking** is still on.

From now on you will see a warning at every boot. That is normal.

**Never relock the bootloader while WINSOC is installed.** You could brick the tablet.

## Step 2. Use the tested firmware

If Settings > Software information already says `X200XXS6DYG6`, go to step 3.

If it says something else, flash the official firmware with Odin: **BL**, **AP** and **CSC**, each in its own slot. Samsung does not allow going back to an older security version, so if Odin rejects it, do not insist: your version has not been tested yet.

## Step 3. Build the WINSOC file

1. Open the `1_odin` folder.
2. Open another window (**Win + E**) in the folder where you extracted the firmware, and put them side by side.
3. Drag the big file (about 9 GB) that starts with **`AP_X200`** and drop it **on top of `ARMAR_ARCHIVO_ODIN.bat`**, not on the empty area. You don't have to type anything. If Windows starts copying the file, cancel and try again.
4. Type **2** for English or **1** for Spanish. The boot menu, the installer and the tablet programs will use that language.
5. It must say **"Known version"** and **"DONE"**. `WINSOC_AP.tar` appears.

If it says **"FAILED"**, the reason is right there. Do not continue without that file.

## Step 4. Flash

1. Turn the tablet off. **Vol+ and Vol-**, plug in the cable, then **Vol+** to continue: download mode.
2. Open Odin and put `WINSOC_AP.tar` in **AP** (not the 9 GB `AP_X200...`). **BL, CP, CSC and USERDATA stay empty.**
3. In Options, leave **only Auto Reboot and F. Reset Time** checked. **Re-Partition and Nand Erase must be UNCHECKED.**
4. **Start**, and wait for the green **PASS**.

The tablet reboots into the **WINSOC INSTALLER** (we call it the workshop). It must say **CONNECTED TO THE PC** in green.

> If the tablet **already had WINSOC**, it boots the old Windows instead. Restart it, hold **Vol+** as soon as the Samsung logo appears and choose **Install or repair Windows**.

| If you see... | Do this |
|---|---|
| **"Plug the tablet into the PC"** | Try another port or cable. It must be a data cable |
| **"Cannot install on this tablet"** | Read the reason. Nothing was changed: you can go back to Android |
| A message that some file is missing | Flash the full official firmware (step 2) and try again |

## Step 5. Install Windows

1. In the `2_instalador` folder, right-click **`INSTALAR_WINSOC.bat`** > **Run as administrator**.
2. Choose the Windows ARM64 ISO.
3. Check that it shows **"WINSOC eMMC-userdata"**, then type **YES** in capitals and press Enter.
4. Wait for **DONE**. It can take 10 to 40 minutes. **Do not unplug the cable.**

If Windows offers to **format a disk**, say **no** and close that window.

If something fails halfway, run the same file again. It starts over with no problem. It works from Windows 10, but if it complains at the drivers step, use a PC with Windows 11.

## Step 6. First boot

1. Unplug the cable. The tablet turns itself off. Turn it on with Power.
2. Wait. **This part is slow** because the GPU is still off. "Just a moment..." can last 20 minutes. All of step 6 took about 25 minutes in our test.
3. Choose language, keyboard and your name. If it asks for a network, tap **"I don't have internet"**.
4. On the desktop, **don't touch anything** for a couple of minutes. A notice appears and it restarts by itself.
5. When it comes back it is smooth, with WiFi, Bluetooth and sound.

## Step 7. Check

1. Open **"WINSOC - check"** on the desktop and wait a minute. Everything must be green.

   ![Check with everything green](https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/chequeo_en_verde.jpg)

2. Open **"WiFi - my networks"** and connect. Only **2.4 GHz** networks appear. It has to be WPA2. The WiFi menu that comes with Windows stays empty: that is normal, use this one.
3. The tablet does not know the time when it starts. The clock corrects itself about **a minute after WiFi connects**. If it is off by hours, change the time zone in Settings > Time & language.

### Recommended: smooth YouTube

YouTube sometimes sends video in **AV1**, which this chip cannot decode. Install the **[enhanced-h264ify](https://chromewebstore.google.com/detail/enhanced-h264ify/omkfmpieigblcllmkgbflkikinpkodlk)** extension in Edge and leave **only "Block AV1"** checked. Uncheck the rest.

---

## The boot menu

Turn the tablet on and hold **Vol+ when the Samsung logo appears**. Move with the volume buttons and select with Power. From there you can start Windows, open the workshop, see the battery, restart or shut down.

The same button does two things, depending on when you press it:

| Vol+ | What it opens |
|---|---|
| **Before** turning on, together with Power and plugged into the PC | The workshop |
| **After** the Samsung logo appears | The menu |

If you don't touch anything it goes straight to Windows. Don't change anything in Device Manager, Boot Manager or Boot Maintenance Manager unless you know what it is.

## USB

- The tablet powers whatever you plug in, from its own battery. A mouse uses almost nothing. A disk or a capture card uses quite a lot.
- **When the battery gets weak, WINSOC cuts USB power** so the tablet doesn't shut down without warning. **WINSOC Power Guard** tells you beforehand with a notification. If you see it, save anything open on USB drives.
- To get USB back, plug in the charger, or unplug the device and connect it again.
- Eject drives before unplugging them.
- If a device needs too much power, use a hub **with its own charger**.
- You can't charge and use USB at the same time.

**HDMI capture card with OBS:** set both things to **1280x720**, the OBS canvas (Settings > Video) and the resolution of the capture card (in its properties). The tablet can't keep up with 1080p: the sound turns robotic and the video falls behind, and OBS doesn't warn you. While recording, right-click the picture and uncheck **Enable Preview**: OBS keeps recording and the tablet has less to do. With the preview on, the video may stutter. On low battery, don't use the capture card with the speakers at full volume.

## Daily use

- **Charging while off:** plug it in and you will see the percentage. A short press on Power shows it again; Power for 2 seconds boots Windows.
- **Fast charging:** it works by itself with a USB PD charger. If the battery reaches 45 °C it drops to normal charging, and goes back to fast when it cools down.
- **Hot battery:** at 50 °C it stops charging, and it resumes below 47. That is not a fault.
- **microSD:** insert and remove it **with the tablet off**. If Windows is running it may not appear. For now it is read-only: you can open and copy what is on it, but not save to it.
- **Windows updates:** you are asked before they download. After a big update the first boot may be slow; restart once.
- **Don't use "Advanced startup" or "Reset this PC"** in Settings > Recovery. That Windows mode has no touch or USB, and the tablet gets stuck there. To repair or start over, use the workshop. We have not tested **big new versions** of Windows.
- **WiFi password:** it is stored encrypted on the tablet. Copying the file to another device is useless, but a program already running on the tablet could read it.

## Common problems

| What happens | What to do |
|---|---|
| "Just a moment..." and it restarts over and over | Enter the workshop and run `ARREGLAR_PRIMER_ARRANQUE.bat` |
| It always shows a blue recovery screen and touch doesn't work | Enter the workshop and run `SALIR_DE_RECUPERACION.bat`. It erases nothing |
| No WiFi, Bluetooth or sound | Enter the workshop and run `COMPLETAR_INSTALACION.bat` |
| Touch doesn't respond | Same: `COMPLETAR_INSTALACION.bat` |
| Brightness goes up and down by itself | Turn **Energy saver** off and on in the quick panel, next to the clock |
| The screen doesn't rotate | Turn the tablet off and start it **without the charger** |
| USB turned off by itself | The battery is weak. Plug in the charger |
| Web pages say they are not secure | Check the clock. Connect to WiFi and wait a minute |
| The microSD doesn't appear | Turn the tablet off, insert it and turn it on again |
| It doesn't charge | Look at the temperature in the check. If it is normal, try another cable |
| It doesn't turn on | Hold Power and Vol- for 20 seconds. If nothing changes, leave it charging for a while |

**Entering the workshop by hand:** choose **Install or repair Windows** in the boot menu. Or, with the tablet off and plugged into the PC, hold **Vol+ and Power** until it appears. Run those files on the PC, as administrator.

If you ask for help, send a photo of the check. **Do not post** `wifid_log.txt`: it contains the names of your neighbours' networks.

## If you already have WINSOC

1.2 does **not** update 1.0 or 1.1: it is a clean install and **erases Windows, your programs and your files**.

1. Copy what you want to keep to your PC or the cloud, and **open the copy** to make sure it works.
2. Your bootloader is already unlocked and you have the right firmware, so start at [step 3](#step-3-build-the-winsoc-file).
3. Do steps 3 to 7 in full. **You also need to flash the new file with Odin**, because the boot part changed.

## Going back to Android

1. Enter download mode.
2. In Odin, load the full official firmware: **BL**, **AP** and **CSC** (the one that says `CSC`, not `HOME_CSC`).
3. **Start**. It erases Windows and leaves the tablet like new.
4. Once Android boots fine, and only then, you may relock the bootloader if you want. Knox does not come back.
