# CounterClock for M5Stack StopWatch

This is the software for a stop watch designed for Roller Derby Jam Timing.
It's made to run on an [M5Stack StopWatch](https://docs.m5stack.com/en/core/StopWatch) ([Shop](https://shop.m5stack.com/products/m5stack-stopwatch-dev-kit-esp32-s3), [AliExpress](https://de.aliexpress.com/item/1005012345507286.html))

![CounterClock in Action](docs/counterclock.jpeg)

## Manual

*A comprehensive manual is planned*

### Buttons

#### Bottom Button (Red)

When the device is off, pressing the button once will turn the device on.
When the device is on, pressing the button twice will completely turn the device off, including the real time clock.

> [!CAUTION]
> To keep the real time clock ticking, set the device to sleep instead of fully powering it off.
> Turning the device off or setting it to sleep will reset the current game state.

#### Right Button (Blue)

The right button always executes the next logical step in the game

* At the Start: Start the first Lineup
* During Lineup:
	* When the Period Clock is stopped: Go to 5 Seconds, Press again to start the Jam
	* Otherwise: Immediately start the Jam
* During Jam: Immediately end the Jam
* During Official Timeout, Official Review or Injury Timeout: End the timeout and move to lineup
* During Halftime: Start the next period
* At the End: Start a new Game

#### Left Button (Yellow)

On the Ready screen, press the left button to open Settings.
The left button starts a Timeout during Jam and Lineup.
During a timeout, the left button cycles through Official Timeout, Team Timeout, Official Review and, when available, Injury Timeout.

Holding the left button for 3 seconds will turn the device to sleep. This will reset the current game state, but keep the real time clock ticking.

#### Reset game

Hold **yellow and blue together for 3 seconds** to return to Ready from any screen. If pressing one button first, start with yellow: blue acts immediately on its own. The countdown replaces the sleep prompt. Release either button early to cancel, then release both before using the buttons again. Game clocks keep running during the countdown.

Reset clears the current game and discards unsaved edits. Saved settings and the real-time clock are preserved.

### Touch Controls

* During Lineup, a Button to go to 5 Seconds immediately is available if the Period Clock is stopped. This can also be achieved by downwards swipe on the screen
* At the end of the game, a Button to start an Overtime Jam is available
* During timeout
	* Holding the `T` icons will switch the mode to Team Timeout and mark a timeout for the corresponding team
	* Holding the `O` icon will switch the mode Official Review and mark the Review for the corresponding team. Holding the icon again will mark the Review as retained.
	* Holding the Period Clock time will open an interface to adjust it
	* Holding the Period and Jam numbers will open an interface to adjust them
	* Holding the Real Time clock will open an interface to change it
* Hold the speaker icon to cycle through normal (one wave), loud (two waves), and mute (crossed-out speaker). The default is normal volume.
* Hold the vibration icon to toggle vibration independently.
* Hold the brightness icon (bottom-left) for half a second to cycle through dim, medium, and full brightness. The default is full brightness.

The watch saves volume, vibration and brightness automatically and restores them before the startup whistle.

### Game settings

Hold the bottom-right wrench for half a second on the Ready screen, during a timeout, or at halftime. On the Ready screen you can also press the yellow button.

Settings opens on **Presets**. Use the arrows or swipe horizontally to switch between **Presets**, **Clocks**, **Rules** and **Touch**.

| Preset | Game rules |
|---|---|
| WFTDA (default) | Two 30-minute periods, 2-minute jams, three 1-minute team timeouts per team, and official reviews. |
| JRDA | Same clock lengths and timeout allowance as WFTDA, with Sudden Scoring and Injury Timeout enabled. |
| Sevens | One 21-minute period and 2-minute jams. No team timeouts or official reviews; every timeout is an Official Timeout. |
| Custom | Your saved clock lengths, period count, team timeout allowance, and JRDA setting. |

Tap `−` or `+` to adjust a value, or hold to repeat. Editing any value on **Clocks** or **Rules** switches to **Custom**. The edit starts from the value shown and restores your other Custom values. Selecting a named preset leaves your Custom settings intact.

| Custom setting | Default | Options |
|---|---|---|
| Period | 30:00 | 5–60 minutes in 1-minute steps |
| Jam | 2:00 | 15–180 seconds in 5-second steps |
| Team timeout | 1:00 | 15–180 seconds in 5-second steps |
| Periods | 2 | 1 or 2 |
| Timeouts per team | 3 | 0, 1, 2, 3 or unlimited (∞) |
| JRDA | Off | Enables Sudden Scoring and Injury Timeout controls |

**Done** applies and saves the selected preset and your Custom values. **Cancel** or either physical button discards changes from the main settings pages.

Game settings and device preferences survive sleep, power-off and battery depletion. The current game still resets. Erasing flash also clears saved settings.

Active clocks keep their current duration. New lengths apply to the next period, jam or team timeout. If a team timeout expires while Settings is open, the overlay closes and discards unconfirmed changes. Applying **Sevens** during a team timeout or review converts the current stoppage to an Official Timeout without charging either team.

Set **Periods** to 1 on the Rules page to go straight to **End of Game** after the first period.

Each team starts with the selected number of `T` markers. Changing a finite allowance preserves timeouts already used. Zero disables team timeouts. With unlimited timeouts, the `T` and infinity symbol stay available after each use.

On the **Touch** page, select **Calibrate Touch** and tap the center of each highlighted target. On the preview screen, touch the display to check that the dot follows your finger. Press blue to save or yellow to cancel. Calibration saves separately from game settings and survives power cycles. **Reset Calibration** restores the default mapping after you confirm with blue.

### JRDA Preset

Select **JRDA** under **Settings → Presets**, or turn **JRDA** on under **Settings → Rules** to use it with Custom values. Press **Done** to apply. Sudden Scoring and interrupted jams belong to the current game only.

**Sudden Scoring:** At halftime, hold **SUDDEN SCORING** for two seconds to switch it on or off. A green button with a checkmark means on; an orange outline with an X means off. Release and hold again to change your choice before starting the next period. The orange `SS` header indicates 60-second regular jams. The five-second lineup shortcut stays available as usual. Overtime uses the configured jam duration.

**Injury Timeout:** Press yellow during a regular jam or during the lineup immediately after a manual call-off. The watch preserves the time left at call-off, so time spent in lineup doesn't count against the jam. Injury is unavailable if the jam ran out of time.

Cycle through the timeout modes with yellow until **INJURY TIMEOUT** appears. Check the `RESUME` time, then press blue to begin a fresh 30-second lineup. The period clock behaves as it does after an official timeout. The same jam resumes with its remaining time, even if the period clock has reached zero. No team timeout is charged.

For example, stopping jam 7 with 43 seconds left and selecting Injury resumes jam 7 at `00:43`. This works during Sudden Scoring too. Injury is unavailable during overtime. The watch allows repeated injury resumptions in one jam for simplicity; officials must decide when the rules require a new jam.

### Sevens Preset

Select **Sevens** under **Settings → Presets** and press **Done** to apply.

Under this preset there is only one Persiod od 21 minutes, and Team Timeouts and Official Reviews are disabled.

### Automatic Actions

* Jam and period numbers advance at the start of each new jam or period. Resuming an injured jam keeps its number.
* When the Lineup clock has run down, the next Jam will start
* When the Jam clock has run down, the Jam will end
* A Team Timeout ends after the configured duration (default 60 seconds) and starts a new Lineup
* The Period clock will immediately stop at a Timeout
* The Period clock will resume if stopped at the start of a Jam
* The Period clock will resume after an Official Timeout when there are less than 30 seconds on the Period Clock ([WFTDA Officiating Procedures 3.2.2](https://static.wftda.com/officiating/wftda-officiating-procedures.pdf))

### Safety Locks

* A jam can not be called off in the first three seconds to prevent immediate call-offs by double pressing the button.
* A jam can not be started during the first second of the Lineup for the same reason.
* The right button cannot end a Team Timeout early.
* An Overtime Jam can not be called off manually. It's still possible to call a Timeout during an Overtime Jam.

### Signals

The Stopwatch provides signals the Jam timer in the form of tones and vibrations resembling the appropriate whistle signals.
Hold the corresponding icons to change the volume or toggle vibration.

Additionally there are some convenient time warning signals:

* Lineup: Signal at 6 Seconds and every Second until the Jam starts (For 5 Secons warnings)
* Timeout: Signal 10 seconds before the configured team timeout limit
* Jam: Signal at 5 Seconds (For Jam Calloff)

### Differences to the Officiating Procedures and Scoreboard

* Lineup Clock counts down instead of up. (It is never stated explicitly, but assumed in [WFTDA Officiating Procedures 2.7 and 6.1.1](https://static.wftda.com/officiating/wftda-officiating-procedures.pdf))
* Timeout is followed by a Lineup instead of the timeout clock continuing until the Jam starts. ([WFTDA Officiating Procedures 4.8](https://static.wftda.com/officiating/wftda-officiating-procedures.pdf) mandates this for the Scoreboard)

## Install

Using [Arduino IDE](https://arduino-ide.org/download.html) follow [these setup instructions](https://docs.m5stack.com/en/arduino/stopwatch/program) for the M5 Board

* M5Stack Board Manager version 3.3.7 or newer
* M5Unified 0.2.15 or newer
* M5PM1 1.0.7 or newer
* M5GFX 0.2.21 or newer

Select the `M5StopWatch` board and upload `counterclock.ino`.
The sketches containing folder must be named `counterclock`, matching the primary `.ino` file.

Alternatively, compile and upload from a terminal with:

```sh
./fla.sh
```

Pass `--port /dev/...` if the serial port is not detected automatically.

The Ready screen shows the firmware version. `fla.sh` injects the current git release tag. Before the first tag it shows the short commit hash. A trailing `*` indicates uncommitted changes to tracked files. Arduino IDE builds and builds without Git metadata show `dev`.

## Additional Resources

* [3D printable case](https://www.printables.com/model/1747065-m5stack-stopwatch-magnetic-grip-case)

![CounterClock with 3D printed case](docs/counterclock-case.jpeg)


## Todo

* [x] Hold Buttons to Rapidly cycle through Numbers
* [x] ~Figure out why Real Time Clock is not preserved~ no rtc battery, implement sleep
* [x] Sleep mode
* [x] Make 5 Seconds accessible via Button
* [x] Visual Indicator of Touch Targets ~in Timeout Mode~
* [x] Improve Settings Overlay Positioning
* [x] JRDA mode with Sudden Scoring and Jam Resume after Injury Calloffs
* [x] Touch Calibration
* [x] Presets
* [x] Sevens Preset
* [ ] Short Track Preset (2 Peroids, 10 Jams)
* [ ] Website Docs with Webflash
* [ ] Wifi connection, CRG Sync
* [ ] Write Manual
* [ ] Make Demonstration Video

## Future Plans

* Wifi Integration with [CRG Scoreboard](https://github.com/rollerderby/scoreboard)
	* Period Clock Sync (Manual and Automatic)
	* Game State Sync
	* Full Remote Control (For Scrimmage Situations without Scoreboard Operator)

## Contributions

Contributions are welcome! If you want to improve something or fix a bug:

* Fork the repository
* Create a new branch
* Commit your changes with a clear message
* Open a Pull Request

Please keep the PR focused on a single topic. If you're unsure about something, feel free to open an issue first to discuss it. Thanks!

You can find open tasks under issues or in the [todo section](#Todo)

Please follow the existing formatting conventions. The project uses tabs.

By contributing, you agree that your code will be dedicated to the Public Domain.

## Code of Conduct

This project follows the Contributor Covenant Code of Conduct. By participating, you are expected to uphold this code.

See the full text in the [code of conduct file](code-of-conduct.md).

## Name and History

![CounterClock in Action](docs/counterclock-prototype.jpeg)

CounterClock is called CounterClock because Roller Derby is played in counter-clockwise direction.
The first prototype of this software was released in 2016 and has been used successfully in many games.

## License

The CounterClock Font is based on [Tom Thumb](https://robey.lag.net/2010/01/23/tiny-monospace-font.html) ([CC-0](https://creativecommons.org/publicdomain/zero/1.0/)).
The CounterClock Software is [dedicated to the public domain](http://unlicense.org/).
