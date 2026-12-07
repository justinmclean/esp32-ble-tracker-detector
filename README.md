# ESP32 BLE Tracker Detector

An M5Stack CoreS3 that finds item trackers, such as an AirTag slipped into your bag, by
noticing which ones stay with you. Then it helps you walk to one. It just listens: it scans
passively and sends nothing.

## How it works

- **Trackers shout.** To be found, a tracker sends a short Bluetooth Low Energy advert
  several times a second for any phone nearby to pick up and report.
- **Each maker has a shape.** The CoreS3 reads every advert and picks out trackers:
  - Apple Find My (maker data `0x004C`, type `0x12`): AirTags, other Find My tags, AirPods
    and Apple devices. A long advert means the tracker is **away from its owner**. A short
    one means the owner's phone is close by, so it is ignored.
  - Samsung SmartTag (service data `0xFD5A`).
  - Tile (service `0xFEED` or `0xFEEC`).
  - Google Find My Device (service data `0xFEAA`, frame `0x40`, or `0x41` when it is away
    from its owner).
  - Chipolo (service `0xFE33`).
- **What stays with you.** Each minute the CoreS3 notes which trackers it heard. One heard
  in at least 70% of the minutes over 10 minutes or more is **with you**. The CoreS3 shows
  it in red.
- **Carry it.** Run the CoreS3 on a battery base or a USB power bank (the CoreS3 SE has no
  battery built in), put it in your bag and go about your day. A
  tracker in a cafe or on a passing bus drops away when you move on; one in your bag
  doesn't. Sitting still, everything nearby that doesn't move (a tracker on a desk, a Mac)
  ends up with you too, so the verdict only means something once you have moved.
- **Following.** Tap a tracker and the CoreS3 shows its signal strength, with Warmer and
  Colder. Higher is closer.
- **Mine.** On that screen, tap **Mine** to mark a tracker as yours. It is left out of the
  "with you" count, listed last in blue, and remembered after a restart (up to 32).

On the list, red is with you, orange is new and away from its owner, yellow is new, grey
is passing and blue is yours. **Up** and **Down** page through the list, six at a time.

### What it can't do

- **Tell yours from someone else's** until you mark them as **Mine**. Apple trackers near
  their owner are ignored, so your own AirTag only shows when your iPhone isn't with you.
  Mine only sticks to trackers that keep their address: Tiles do; SmartTags, and Google
  tags near their owner, come back as new ones.
- **Follow a SmartTag for long.** SmartTags change their address every 15 minutes, so one
  starts again as a new tracker. Google tags do too, unless they are away from their owner.
  AirTags away from their owner keep their address for a day, and Tiles never change it.
- **Hear trackers that are off or out of battery.** Some cheap trackers also advertise in
  ways not listed above.

## Privacy

Addresses are scrambled with a random number picked on first start and kept in the
CoreS3's flash. The only other thing stored is the scrambled values of the trackers you
mark as yours. Nothing is sent.

## Run it

Needs [PlatformIO](https://platformio.org). From `firmware/`:

```bash
pio run -t upload
```

If the upload can't connect, hold the reset button for about 3 seconds until the green
light comes on, then upload again.

Over serial (115200):

- `log` prints the trackers every 5 seconds.
- `forget` clears every tracker marked as yours.
- `fast` makes a minute 5 seconds, so a demo shows "with you" in under a minute.
- `shot` sends the screen to `tools/screenshot.py`.
- `tap X Y` touches the screen there.

## Licence

MIT (`LICENSE`).
