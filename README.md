# ESPHome on the Zemismart ZM606 (Matter over Wi-Fi wall switch)

<img src="images/zemismart-zm606-3gang.jpg" width="330" alt="Zemismart ZM606, 3 gang"> <img src="images/pcb-uam026.jpg" width="300" alt="The back of the button board, with the UAM026 module">

The [Zemismart ZM606](https://www.zemismart.com/products/zm606) is a push-button wall switch that speaks Matter over Wi-Fi. Inside is a **Uascent UAM026** module with a **Beken BK7231N** chip, and it can run [ESPHome](https://esphome.io). You open the switch once and write over serial, **without soldering**. After that, updates go over Wi-Fi.

## Status

| Model | Pin map | State |
|---|---|---|
| **3 gang** | done, see below | ESPHome runs on a real unit in a wall; Wi-Fi updates work |
| 1 gang | not mapped yet | planned |
| **2 gang** | done, see below | ESPHome runs on a real unit in a wall |
| **4 gang** | done, see below | ESPHome runs on a real unit in a wall |

This comes from **one unit of each model**. Yours may have a different board or firmware, so make the backup, and compare the numbers below before you write anything.

> ### ⚠️ Read this first
> - **Mains voltage can kill.** Do all serial work with the button board **off the wall and unplugged from its mains base**. Never connect a computer to a board that has mains power.
> - **3.3 V only**, for both power and signals. 5 V on TX/RX can destroy the chip.
> - You lose Matter. Going back by writing your backup should work, but **we haven't tested it**.
> - The backup contains your **Wi-Fi password and Matter keys**. Never share it.
> - The sticker on the module is the **Matter pairing code**. Cover it in photos (it's covered in ours).

## Pin map

The models share their pins, counted from the bottom button up:

| Button (its pin) | Relay **and** light | 4 gang | 3 gang | 2 gang |
|---|---|---|---|---|
| P8 | P6 | 1 (top) | | |
| P7 | P24 | 2 | 1 (top) | |
| P10 | P26 | 3 | 2 | 1 (top) |
| P23 | P14 | 4 (bottom) | 3 (bottom) | 2 (bottom) |

P6 was found by how it behaves electrically (it reads low at rest, like the other light pins). We haven't tested the relay on it.

- Buttons are active low and need the internal pull-up.
- **P10 is also the serial RX pin**, so the ESPHome logger must be off (`baud_rate: 0`).
- **P11 enables the lights.** They work while P11 is released (input with pull-up) and stay dark when it's driven.
- **Each relay shares its pin with its light:**

| Pin state | Relay | Light |
|---|---|---|
| driven high | on (click) | off |
| driven low | off | **bright** |
| input with pull-up | off, silent | **dimmed** |

So the light is on while the relay is off, which is also how the original firmware behaves. For switches used only as "virtual" buttons, the trick is to **use bright and dimmed instead of on and off: the relay never clicks**. A single light can't be fully dark without its relay switching on.

The 10-pin connector to the mains base is labelled `K1`–`K4`, `5V` and `GND` on the board.

## What you need

- The switch, and a way to open it
- The printed [jig](jig/) and 5 male Dupont/jumper pins, or solder five wires instead
- **One** of these:
  - **A. A USB-UART adapter with 3.3 V logic** (CP2102, FT232, CH340…)
  - **B. An ESP32-C3 board**, used as the adapter. This is what we used.
- Python 3.12 or 3.13, and ESPHome (we used 2026.12.2)

### Which one?

**We tried a CH340 adapter first and it kept dropping out**: its small 3.3 V output couldn't run the chip. The ESP32-C3's 3.3 V output could, so our backup and write were both done with B.

An adapter is the standard way to flash these chips and should work the same, but **we haven't completed it on this board**. Power the board from a solid 3.3 V supply (500 mA or more) with its GND joined to the adapter's GND, not from the adapter's own 3.3 V pin.

## The jig

<img src="images/jig-pin-side.png" width="280" alt="Jig, label side"> <img src="images/jig-angle.png" width="280" alt="Jig, at an angle">

It sits on the module and presses five ordinary jumper pins onto its pads. Files, print settings and the generator are in [`jig/`](jig/).

Hold the **labels towards you, with ANT at the module's antenna**. The pads are then:

| Pad | Where |
|---|---|
| TX | right side, 1st from the antenna |
| RX | right side, 2nd |
| GND | right side, last |
| EN | left side, 3rd from the antenna |
| 3V3 | left side, last |

## Wiring

**A. USB-UART adapter** (TX and RX cross over)

| Module | Connect to |
|---|---|
| TX | adapter RX |
| RX | adapter TX |
| GND | adapter GND **and** supply GND |
| 3V3 | 3.3 V supply |
| EN | free; touching it to GND for a moment should reset the chip |

**B. ESP32-C3**

<img src="images/jig-connected.jpg" width="480" alt="The jig on the button board, wired to an ESP32-C3">

*Our setup: the jig pressed onto the module, wired to the ESP32-C3 at the bottom left. The loose white part is a second jig, showing the side that fits over the module. Follow the table, not the wire colors.*

| Module | ESP32-C3 |
|---|---|
| TX | GPIO4 |
| RX | GPIO5 |
| EN | GPIO6 |
| GND | GND |
| 3V3 | 3V3 |

Flash [`tools/esp32c3_bridge`](tools/esp32c3_bridge/) onto the C3 first:

```sh
arduino-cli compile -b esp32:esp32:esp32c3:CDCOnBoot=cdc -u -p <port> tools/esp32c3_bridge
```

Its serial output (115200) is a live contact meter. `G4 0% G5 0%` means no contact: press the jig, mostly on the TX/RX side. `LINKED` means the chip answered, and the C3 is now a plain adapter.

## 1. Back up the original firmware

```sh
python3 -m venv .venv && . .venv/bin/activate
pip install -r tools/requirements.txt
mkdir -p backup && chmod 700 backup

ltchiptool flash info -d <port> bk7231n
ltchiptool flash read -d <port> -b 115200 bk7231n backup/original.bin
```

- **Adapter:** start the command, then power-cycle the board. The chip only listens for a moment after it starts.
- **ESP32-C3:** wait for `LINKED`, close the serial monitor, then run the command.

It takes about 3 minutes. The file must be exactly **2,097,152 bytes**. **Don't continue without it:** the next steps use it.

What we saw, for comparison:

| | |
|---|---|
| Chip | BK7231N, 2 MiB flash |
| Bootloader CRC | `0xAE323E12` ("unknown" to ltchiptool) |
| Encryption key | reads as all zeros, **but it isn't** (see below) |

## 2. Build ESPHome

```sh
pip install esphome
cd esphome
cp secrets.yaml.example secrets.yaml      # then fill it in
esphome compile zm606-3gang.yaml          # the first build FAILS with ZeroDivisionError: expected
python3 ../tools/patch_ltchiptool.py      # fixes that
esphome compile zm606-3gang.yaml
```

| File | What it is | Tested |
|---|---|---|
| `zm606-3gang.yaml` | Buttons, relays and lights as normal Home Assistant entities | compiles; **not run on a switch yet** |
| `zm606-2gang-p2p.yaml`, `zm606-3gang-p2p.yaml`, `zm606-4gang-p2p.yaml` | Call Shellys, Home Assistant or ACs directly, see below | the same logic runs on our switches |
| `pin-finder.yaml` | For mapping other models | an almost identical version mapped the 3 gang |

## 3. First write, over serial

```sh
cd ..
python3 tools/make_image.py backup/original.bin \
  esphome/.esphome/build/zm606-3gang/.pioenvs/zm606-3gang/image_bk7231n_app.0x011000.crc backup/new.bin

python3 tools/write_flash.py <port> backup/new.bin         # adapter
python3 tools/write_flash.py <port> backup/new.bin --c3    # ESP32-C3
```

`write_flash.py` checks every block, and if the jig slips it reconnects and continues. It doesn't touch the bootloader or the Wi-Fi calibration. Ours took a bit over a minute.

At the end it restarts the chip, and the switch should appear on your Wi-Fi within half a minute.

## 4. Put it back, and update over Wi-Fi from now on

Disconnect everything, **breaker off**, put the switch back together, breaker on. From then on:

```sh
esphome upload zm606-3gang.yaml --device <switch address>
```

## Bonus: buttons that call devices directly, with no hub

With the `-p2p.yaml` file for your model, every button has an **action** and a **target**. You edit both on the device's page in Home Assistant, and the switch keeps them. Button 1 is the top one.

| Action | Target | The light is bright when |
|---|---|---|
| **Shelly** (Gen2+) | `192.168.1.101/4` (address / output 1-4) | the Shelly says its output is on |
| **Home Assistant** | `input_button.room_off, binary_sensor.room_active` (what to run, what the light follows) | the second entity is on |
| **AC** (a CoolMaster unit) | `192.168.1.110/L1.001` (CoolMaster address / unit), optionally `, climate.bedroom` | the unit is on |

A **double click** and a **long press** (0.6 s) each have their own action and target, written the same way. The light only follows the single click. They cost a little time, and only on buttons that use them: with a double click set, a single click waits 0.35 s for a second one; with a long press set, it runs when you let go. We tested this timing in simulation, not yet by hand on a wall switch.

Each button also gets, in Home Assistant:

- **relay**: a switch for the relay inside, off at startup and not tied to the button. The button's light is dark while it's on.
- **light**: what the light on the wall does: `On`, `Dimmed`, or `Off` while the relay is on.
- **status**: what the button controls, or what's wrong.
- **press**: the same as a click on the wall. Two quick ones are a double click. There is also a **long press** button, disabled by default.
- **round trip**: milliseconds from the press until the Shelly called back (for an AC, until the CoolMaster accepted the command).

The switch itself reports its chip temperature, memory, CPU load, Wi-Fi signal, last round trip and last restart reason (`p2p_chip.yaml`).

How a Shelly button works:

1. A press calls `Switch.Toggle` on the Shelly.
2. The Shelly switches the light and reports it, by **webhook** or by **UDP** (next section).
3. **Only that report sets the button's light**, so it also follows changes made from an app or another switch. On our network, press to light took about 80-130 ms.

Shelly and AC buttons keep working when Home Assistant is down. The switch creates its own webhooks, moves them when you change the target, and corrects them if its address changes. Neither webhooks nor UDP messages are resent when they get lost, so it also asks the Shelly 0.8 s after a press that got no answer, and every 10 seconds in any case. `http://<switch>/state` shows everything as JSON.

### UDP: better with many switches

A Shelly calls its webhooks one after the other, and holds at most 20. With 10 webhooks on one output, our last switch heard about it after about a second. Shellys can also send every change once, by UDP multicast, to any number of listeners:

1. On the Shelly's own page: Settings, **RPC over UDP**, destination address `239.255.76.1:4676`, listening port empty.
2. Restart the Shelly. **Its outputs may switch off or on, depending on its power-on settings.**

The switch notices by itself within a minute, listens to UDP for that Shelly, and removes its own webhooks there. If nothing is heard for 200 seconds, it goes back to webhooks. `via` in `/state` shows which one is in use.

In our test, 97 changes made elsewhere all arrived, in 72 ms (median). An earlier run lost 1 of 90. With a simulated Shelly that never sent UDP, the 10-second check found every change. The Shelly and the switches must be on the same network, and anything on it can read these messages.

### Callbacks clean up after themselves

A Shelly holds at most 20 webhooks, so old ones shouldn't pile up. Whenever a switch adds, changes or removes its webhooks on a Shelly, it also looks at the ones other switches left there:

- It asks each of those switches `GET /uses`, which lists the Shelly outputs its buttons use, and removes a webhook only if the switch it points to answers that it no longer uses it.
- No answer, or an answer from anything else: the webhook stays. So if you take a switch out for good, delete its webhooks on the Shelly yourself, or set its buttons to None first.
- If a Shelly calls about a button that no longer uses it, the switch ignores the call and cleans up on that Shelly.
- Webhooks that don't match the switches' own name and address pattern aren't even asked about.

### Notes


- **Shelly:** give your Shellys fixed addresses. Shellys with a password aren't supported.
- **Home Assistant:** allow it once per switch: ESPHome integration, the gear next to the device, "Allow the device to perform Home Assistant actions".
- **AC:** it uses the CoolMaster's plain TCP port, 10102; its `ls` command lists the units. There is no regular polling: the light changes as soon as the command is accepted, and a check 3 seconds later corrects it if needed. A CoolMaster can't report changes made elsewhere, so for those add the unit's `climate` entity to the target and Home Assistant will pass them on. We tested this against a simulated CoolMaster and Home Assistant, and only read from a real CoolMaster.
- **Security:** anything on your network can call the switch's `/b/` address, which only accepts calls from the Shelly that button uses and only changes its light.

## Why it needs special handling

- **The hidden key.** The chip encrypts its program. It reports the key as zeros, but the program is really encrypted with Uascent's own key, which is [already public](https://github.com/libretiny-eu/ltchiptool/issues/78). We confirmed it by decrypting our backup.
- **A bug in the build tool.** ltchiptool divides by zero with this particular key. `patch_ltchiptool.py` changes one line; the result matched the original firmware on every word we compared.
- **A different memory layout.** The program area, update area and Wi-Fi calibration aren't where Tuya boards have them.
- **The signature.** The original firmware ends with a small signature (RBL) over the encrypted program, and the bootloader contains an "App verify failed" message. ESPHome's build puts its signature elsewhere, so `make_image.py` writes a correct one in the original place. We didn't test whether the bootloader refuses to start without it.

## Troubleshooting

| Problem | Try |
|---|---|
| No answer from the chip | Swap TX and RX; press on the TX/RX side; power-cycle while the tool is waiting |
| Works, then drops | Power: use a stronger 3.3 V supply |
| Written, but nothing happens | The chip may still be in its bootloader: power-cycle it. The jig's EN pin never reset ours |
| `ZeroDivisionError` | Run `patch_ltchiptool.py`, then build again |
| MAC is `C8:47:8C:42:00:48`, bad Wi-Fi | Wrong `board_flash.calibration` |
| On the Wi-Fi, but only port 8892 answers | ESPHome's safe mode, after many short power-ups: upload again over Wi-Fi |
| Lights stay dark | P11 is being driven; release it |
| The P10 button does nothing | The logger is using P10; set `baud_rate: 0` |

## Help map the 1 gang model

We'll map it when we get to it; going by the others, P23 and P14 are a good first guess. If you get there first: back up, flash `pin-finder.yaml`, press each button and note its pin, then try P24, P26, P14 and P11 with the `drive` action, and open an issue. **Don't post your backup or your pairing code.**

## Credits

- [msacharewicz](https://github.com/msacharewicz/home-assistant-config/blob/main/esphome/packages/oxt_m222.yaml), divadiow and kuba2k2, who got ESPHome running on another Uascent relay in [ltchiptool issue 78](https://github.com/libretiny-eu/ltchiptool/issues/78). The key, the layout and the fix come from there.
- [LibreTiny](https://github.com/libretiny-eu/libretiny), ltchiptool, bk7231tools and ESPHome.
- [CaptAngry](https://www.printables.com/model/1190569-esp-12ef-cb3s-programmer-jig-pogo-pins), for the original jig.
- Written with Claude Code.

## License

- Code and text: [MIT](LICENSE).
- `jig/` and the jig pictures: [CC BY-NC 4.0](jig/LICENSE.md), like the original.
- The product photo is © Zemismart, from their product page, used only to identify the device. It isn't covered by the MIT license.

Not affiliated with Zemismart, Uascent, Shelly or ESPHome. **You do this at your own risk.**
