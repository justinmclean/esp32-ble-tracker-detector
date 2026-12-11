# ESP32 BLE Tracker Detector

An M5Stack CoreS3 that finds item trackers, such as an AirTag slipped into your bag, by
noticing which ones stay with you. Then it helps you walk to one. It just listens: it scans
passively and sends nothing.

## How it works

- **Trackers shout.** To be found, a tracker sends a short Bluetooth Low Energy advert
  every few seconds for any phone nearby to pick up and report.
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
- **Changes of address.** Many trackers change their Bluetooth address every 15 minutes or
  so, and each new address looks like a new tracker. The CoreS3 tries to spot the change, by
  what the tracker sends and when it sends it, and carries on counting. See below.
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
  Mine lasts through the changes of address the CoreS3 spots, but after a restart it only
  knows the trackers still using the address you marked.
- **Follow every tracker through a change of address.** When it misses one, the tracker
  starts again as a new one. SmartTags change address every 15 minutes, and Google tags do
  too, unless they are away from their owner. AirTags away from their owner keep theirs for
  a day. Some Tiles change theirs and some don't.

### Spotting a change of address

A new address is taken to be a tracker heard before if, surest first:

1. It sends exactly what the old address did.
2. It pings when the old one was due. Each tracker pings at a steady rate, plus a random 0
   to 10 ms, so its next ping can be predicted closely. The CoreS3 learns the rate of each.
3. It pings 0.1 to 0.4 seconds early, as some Tiles do when they change what they send too.

The last two need a good signal and a tracker that has been with you for 5 minutes, because
in a crowd a faint or passing tracker leaving as another arrives looks the same. If it isn't
clear which tracker is which, it leaves them apart. If it hears the old address again, it
undoes the match.

In 40 minutes of adverts from 18 or so Tiles, it followed 17 changes of address and got none
wrong, missing a few that were faint or irregular. It hasn't been tested on SmartTags or
Google tags.

## Privacy

Addresses are scrambled with a random number picked on first start and kept in the
CoreS3's flash. The only other thing stored is the scrambled values of the trackers you
mark as yours. Which addresses belong to the same tracker is kept in memory, and lost when
it restarts. Nothing is sent.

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
