# Windows and Surface play check

## Windows solo first

1. Use the same Podrace beta on both machines. On Windows select the Japanese 1.0 folder
   on **Play** with **PC** chosen. Set **Refresh rate** to Automatic, **VSync** on and **Resolution** to
   640 × 480, which has looked smoothest in motion so far. 1600 × 1200 is sharper. Note the monitor, GPU,
   Windows refresh setting and whether variable refresh is enabled.
2. **Play solo → Start** with **Windowed** off, then on. From the first logo on, circles must be
   round with black bars at the sides, never stretched. Check the picture and controls.
   Then play the same room once per change, putting each back before the next: **VSync** off, then
   variable refresh switched the other way in the driver, if the display has it. Say which feels
   best. Alt+Tab out and back twice in each. Check for black screens, stalls, missing effects or lost
   input. Quit the game normally.
   If the game freezes, wait 10 seconds before closing it so the log can say where. After a freeze or
   a crash, export the logs. Earlier runs are in there too.
3. Close Podrace completely. In the release folder containing `podrace.exe`, type `cmd`
   in Explorer's address bar and press Enter. Run `set PODRACE_PC_STOCK=1`, then
   `podrace.exe`. Choose **Play solo → Start**. Use the game's own controls. Let the opening
   play, start a new game and stand still for one minute in the diner. Play into
   Negotiations. Quit normally. **Settings → Help and logs → Export logs…** and label the
   archive `Windows-stock-60`. Quit Podrace and close that command window.
4. Start Podrace normally. Repeat the same route and minute in the diner fullscreen.
   Export as `Windows-Podrace-60`. Keep resolution, refresh and graphics settings fixed.
   If available, repeat both runs at 120 Hz. Export before the next run.
   Check that the logs show the intended refresh and renderer. Record any fallback.

## Co-op on two networks

1. Put Surface on a separate internet connection. Note both connection types. Use
   **Play** with **PC** chosen, Auto delay and the same beta. Host on Windows, join from Surface,
   allow the firewall prompt for the game, and record time to connect and ping.
2. Start a new game. Join Player 2 at the diner and play Negotiations. Compare controls,
   frame pacing, fades and loads with solo. Pause and resume. Try Ctrl+Shift+R together
   once (one player presses it). Export both logs before restarting if anything went wrong.
3. Disconnect one network for about five seconds, reconnect and check that both games
   resume in the same place. Continue through Episode I, aiming for an hour of play.
   For the short first session, stop after about 45 minutes instead.
   Swap hosts once after exporting both logs. The new host supplies the saves.
4. For each problem note the time, frame if visible, room, action, ping, who felt it and
   what each screen did. Capture a short clip if possible. Stop on a desync and save logs.
5. Send the solo archives and both **Export logs…** archives per session, labelled with
   machine, host and time. Include **pc-game.log** for solo and **pc-run.log** from both
   seats for co-op, plus the notes and clips. Export before starting another game.
