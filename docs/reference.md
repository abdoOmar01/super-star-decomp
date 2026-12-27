# Comparing with Mesen 2

`tools/reference.py` plays a replay in this program and in Mesen 2 and compares memory and
pictures. Mesen is not part of the project. It has to be put there once:

1. Unpack `Mesen.exe` (2.1.1, Windows) into `build/ext/mesen/`.
2. Put this `settings.json` beside it. With that file there, Mesen keeps everything in its
   own folder and leaves an installation in `Documents/Mesen2` alone:

```json
{ "Version": "2.1.1",
  "Debug": { "ScriptWindow": { "AllowIoOsAccess": true, "ScriptTimeout": 60 } },
  "Snes": { "RamPowerOnState": "AllZeros", "EnableRandomPowerOnState": false, "DisableFrameSkipping": true,
            "Port1": { "Type": "SnesController" } } }
```

The two do not take exactly the same time for everything, so a picture is compared with
those up to 4 frames around it. Mesen's result is kept in `build/reference/` and used again
until the replay, the script or the settings change (`--fresh` runs it anyway).

## State

`spring_breeze`, 6000 frames, every 20th picture: 282 of 300 the same. Exact to the byte and
the frame up to 3820. After the loading before the stage the two are up to 2 frames apart;
the 18 pictures that differ show the same scene with an animation in another phase (a
blink, a pose, a star), always less than 1 % of the pixels.
