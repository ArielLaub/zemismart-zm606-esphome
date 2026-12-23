# Solderless jig for the UAM026 module

Holds five ordinary male jumper (Dupont) pins against the module's pads. It fits modules with the ESP-12 outline.

| File | Holes | Notes |
|---|---|---|
| `jig_1.35mm.3mf` | 1.35 mm | The size we ended up using; start here |
| `jig_1.35mm_tight_tx_rx.3mf` | 1.35 mm, TX and RX 1.27 mm | For when the TX/RX pins wander off their pads |
| `jig_1.20mm.3mf` | 1.20 mm | We moved from this size to the looser one; try it if your pins are loose in 1.35 |
| `make_jig.py` | any | Blender script that makes the files from the original model |

## Printing

- Label side **down**, as it opens. It's flat, with no overhangs and no supports.
- 0.4 mm nozzle, 0.16 mm layers, PLA.
- Two colours: filament 1 = body, filament 2 = labels (black). One colour works too: give both parts the same filament.

## Using it

1. Push the pins in from the label side until they stick out a little on the other side.
2. Put it on the module with **ANT** at the antenna.
3. Press down evenly. TX and RX lean slightly apart, because their pads are too close together for two plugs side by side.
