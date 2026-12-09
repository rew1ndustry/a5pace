# a5ur22c: the UR22C window

A window for the mixer and effects built into the Steinberg UR22C. It has every setting the `ur22c` command has.

## Starting it

Choose **a5ur22c** from the applications menu, or run:

```
a5ur22c.a5p
```

## Using it

- Pick **Input 1** or **Input 2** at the top. Input settings and channel strip settings follow that choice.
- A change goes to the card as soon as you make it.
- Drag a slider, or use the mouse wheel over it for single steps. Click it and the arrow keys work too.
- Rest the mouse on a setting's name to see its number and range.
- Press **Re-read card** after changing something with the knobs, another program or the `ur22c` command.
- The **By number** tab reads and sets any parameter from 0 to 195.

## Insert effects

The **Insert FX / channel strip** tab shows only the knobs for the effect selected in **fx-type** on the chosen input. To hear them, set **fx-enable** to on and listen to the input through the card's own monitoring.

## The Unknown tab

One slider for each of the 102 numbers that have no name, with its id and range. The ranges were found with `tools/ur22c-probe`, which wrote test values on input 1 and read them back. The card's own idea of what each means is unknown, so move them gently and note what you hear.

- A few are tied to named settings. For example 10 and 20 sit beside the mutes and moved them when probed.
- Ranges ending at 16383 were stopped by the probe's limit, so the true top may be higher.
- Ranges of 0 to 0 accept nothing else, and the slider is greyed.
- The tab only reads the card when you first open it.

## Presets

Type a name and press **Save**. Choose a name and press **Load** to put it back.

- **Global preset**: every named setting for both inputs, the shared settings (including loopback and main volume), and everything in the amp area, numbers 101 to 175.
- **Compressor**, **EQ** and **Whole channel strip** presets: taken from the chosen input, and can be loaded onto either input.
- **Clean**, **Crunch**, **Lead** and **Drive** amp presets: one for each amp.
- **Reverb** presets: the reverb is shared by both inputs.

The whole channel strip preset holds the compressor, EQ, morph and strip output. It does not hold the insert FX choice or on/off.

Loading a global preset can change the main volume, so turn your monitors down if you are unsure what it holds.

Presets are kept in one file, which you can copy to back them up:

```
~/.local/etc/a5ur22c/presets.json
```

## What is not certain

Only loopback and input volume were checked against the sound of this unit. The other names come from a map of the UR44C and some may be wrong. The amp knob names come from the same map. The output, speaker and mic numbers for Crunch, Lead and Drive are inferred from the spacing of the amp settings, so check those by ear. The clean amp modulation switch (chorus, off, vibrato) is number 116, found by the same reasoning. The card accepts it but it has not been heard. The noise gate switches have not been found on this unit.
