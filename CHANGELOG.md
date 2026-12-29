# Changelog

What changed in each version of Overlook. Each release on GitHub shows its section of this file.

## [Unreleased]

## [0.6.0] - 2026-12-30

New places for the clock, text that rolls when it changes, profiles, a sun and a moon, and rain that costs much less. Your settings from 0.5.1 carry over; some are on another page than before.

### Highlights
- **Put the clock where you want it:** in any corner or in the centre of the screen, on each monitor. The screensaver's clock can have a place of its own.
- **A clock that rolls:** when the minute changes, the old digit rolls up as the new one comes in, like on a counter. The date, the weather and the song do the same.
- **Profiles:** keep several setups and switch between them from the tray menu.
- **Sun and moon:** with weather effects on, clear skies show a soft sun, or the moon in its real phase.
- **Paper:** a second style for the weather effects, with flat shapes that look cut out of paper.
- **Better weather effects:** rain, snow, drizzle, hail and lightning look more real.
- **Easier to read:** the time stays centred under the date at every minute, text is stronger by default, its shadow is clearer, and Settings tells you when it is hard to read on your wallpaper.
- **A calmer settings window:** less used settings are folded away, new ones have a **New** label, and one button restores the defaults.
- **A new icon**, and a screensaver that fades in.
- **35 fixes:** the mouse no longer hitches when effects start, fog no longer greys dark wallpapers, day turns to night right at sunset, and more.
- **Still light:** rain and thunderstorms use 80 to 90% less CPU than in 0.5.1, now around 1% of one core. With no effects on, Overlook uses about 0.1% or less, and about 10 MB less memory than before. Snow now costs about 1% too, and 30 to 45 MB more memory, because it is drawn in a new, more realistic way. [All the numbers](https://github.com/wallbangz/Overlook/blob/v0.6.0/docs/DETAILS.md#what-it-costs), measured on an NVIDIA card.

<img src="https://raw.githubusercontent.com/wallbangz/Overlook/v0.6.0/docs/cost.png" width="800" alt="Bar chart of Overlook's CPU use, 0.5.1 against 0.6.0, on a 1440p screen at 240 Hz and a 4K screen at 60 Hz. Rain and thunderstorms use 80 to 90% less, snow goes from 0 to about 1% of one core.">

### What you will notice after updating
- **The clock rolls** to the next minute, day, weather or song. To have the fade back: Settings › Clock › **Changing text**.
- **The `1` is wider**, so that the time stays centred.
- **Text is a little stronger** where you never changed its opacity. If you did, your value is now used exactly, so the small lines can be fainter than before on a busy wallpaper. Settings › Look says so when they are hard to read.
- **The shadow is clearer**: a tight dark edge around the letters and a soft glow, best seen around the small lines on a busy wallpaper. If you changed the shadow's values in `Overlook.ini`, yours stays as it is. To have the old one back: `ShadowStyle=single` there.
- **Clear skies have a sun or a moon**, if you use the weather effects. **Sun and moon** under Settings › Weather › Effects turns them off.

**Do you have AMD or Intel graphics?** Rain, snow and hail are drawn in a new way that has only run on NVIDIA cards so far. If something looks wrong or slow, please [open an issue](https://github.com/wallbangz/Overlook/issues/new) with your graphics card's name.

<details>
<summary><b>Every change in detail</b></summary>

### Added
- **The clock can sit in a corner or in the centre of the screen** (Settings › Look › Position, `Position`), per monitor. In a corner it is smaller, with the date, the weather and what is playing on one line each under the time, all lined up with the screen's edge. The weather line there shows the temperature and what is due, such as rain or the sunset, and leaves out the high and low. The clock keeps clear of the taskbar, and in the left corners of the first column of desktop icons. In a corner the time doesn't move when the weather or a track comes or goes. While the clock is in the top right corner, the weather effects' sun and moon are in the top left one. **Top centre**, where it has always been, stays the default.
- **Profiles** (Settings › General, `Profile`): keep several setups and switch between them there or from the tray menu. A profile holds the Clock, Look, Weather, Now playing and Screensaver settings for every monitor; what is on General stays the same. Your settings until now are the profile *Default*, and a new one starts as a copy of the one in use.
- **A sun on clear days, and a moon on clear nights** (Settings › Weather › Effects, `WeatherEffectsSun`): a soft sun with short, faint beams in the top right corner. Its beams turn a little as the minute changes and then rest, so a clear day still costs almost nothing. At night, a moon with a soft glow, among stars, in its real phase and with its real face, drawn from NASA's map of it. In the Paper style it glows on two round sheets of paper. On by default when weather effects are on; turn off **Sun and moon** to keep clear skies empty, as before. **Effect** can also show the sun or the moon whatever the weather and the hour.
- **A second style for the weather effects: Paper** (Settings › Weather › Effects › Style, `WeatherEffectsStyle`): flat shapes that look cut out of paper, in the wallpaper's own tones. Clouds, rain, snow, sleet, fog and a lightning bolt, a sun and a moon. **Smooth**, the style until now, stays the default.
- **The screensaver's clock can have a place of its own** (Settings › Screensaver › Position, `ScreensaverPosition`), per monitor: top centre, centre or any corner, whatever the desktop clock's position is. Before, it was centred or as on the desktop. Both are still there and nothing changes by itself: **Centre** stays the default.
- **Restore default settings** (Settings › General): one button puts every setting back as on first install, for all monitors. It asks first and keeps your settings as a profile called *Before restore*, and **Undo changes** brings them back while the window is open.
- **New settings are easy to find after an update.** Each has a small green **New** label in the settings window until you use it once, and the pages and closed cards that lead to one say how many are inside. **Mark all as seen**, beside a page's title, takes them all away. A first install shows none.
- **Debug page** (Ctrl+Shift+D in Settings): **Fixed time** makes the desktop clocks stand still at a time you type, with the sky and night dimming of that hour and **FAKE TIME** under each clock, and **Play the number change** shows the digits change without waiting for the next minute. **Full weather line** fills the line with made-up weather and every extra, marked **FAKE WEATHER**, and **Moon phase** shows any phase of the moon.

### Changed
- **The clock rolls** (Settings › Clock › Changing text, `TransitionStyle`): when the minute changes, the old digit rolls up out of sight as the new one comes in from below, like on a counter. The date, a new song and the part of the weather line that changed do the same. Every clock does this now, also after an update; choose **Fade** and they fade into each other as before. With Windows' **Animation effects** switched off they fade too.
- **The time no longer looks off centre.** Its colon stays exactly under the middle of the date at every minute, and both ends of the time are now nearly the same distance from it. For that the time uses the font's equal-width digits, whose `1` is wider and has a foot; the narrow `1` pushed times like 11:44 or 04:11 up to 50 px to one side. This is how every clock looks now, so the settings for it are gone: **Fixed-width digits** (`FixedDigits`), `CentreOn` and `OpticalCentring`. An `Overlook.ini` that still has them is fine; they are ignored.
- **Stronger text by default**: `Opacity` is 90 instead of 80, `SecondaryOpacity` (the weather and now-playing lines) 80 instead of 70, and `NowPlayingPausedOpacity` 60 instead of 50. If you already have Overlook, the first start after the update brings these values too, in every profile, but only where a value was still the old default. Anything you set yourself stays, and so do the values set for a single monitor. To go back, set the old value again: this happens only once.
- **A clearer shadow** (`ShadowStyle`): a tight dark edge around the letters over a soft glow, each sized to its line. The weather and now-playing lines gain the most, above all on busy wallpapers, where the old single blur spread too thin to help them, and less of the wallpaper around the clock is darkened there. If you changed `ShadowOpacity`, `ShadowBlur` or `ShadowOffsetY`, your shadow stays as it is; `ShadowStyle=single` brings the old one back for everyone else.
- **Your opacity is always used as set.** **Adapt to busy wallpapers** (`AdaptiveLegibility`, on by default) used to make the weather and now-playing lines stronger than their slider said. Now it only strengthens the shadow and picks light or dark text, whichever reads better, and it counts the weather effects' own clouds in front of the wallpaper too (not while Windows' **Animation effects** are off, as there are none then).
- **Settings tells you when text is hard to read** (Settings › Look, under **Opacity**): a note appears when the opacity leaves the clock, or the weather and now-playing lines, too faint on your wallpaper, and says from which value on it is clearer. It is only advice: nothing is changed for you. Text you hide with 0 % gets no note.
- **The weather line is easier to read on a busy day.** Each icon sits closer to its own number and a little further from the one before it. In the 12-hour format the rain hour is shorter: `60% at 3 PM` instead of `60% at 3:00 PM`.
- **Overlook has a new icon**: a clock rising behind a hill. It fills its space on the taskbar like other apps' icons and is drawn for every usual display scaling, so it stays sharp. The tray icon shows the same clock and hill in white or black, to match the taskbar.
- **The settings window is calmer.** The settings themselves are the same, but each card now shows its main setting and keeps the less used ones inside, behind a chevron; the line under its title says how they are set. With one monitor chosen under **Settings for**, settings that are shared by all have an *All monitors* tag, and a closed card names what that monitor has its own value for. The links to Windows' own settings are one line at the bottom of a page.
- **Some settings moved.** A new **General** page has what is the same on every monitor: which monitors show a clock, Start with Windows, updates and the diagnostic log. **Night dimming** and **Pixel shift** are on Look, **Minute transition** is on Clock, and the Monitors page is gone.
- **Rain and snow look like the real thing** (Smooth style). Every drop and flake now has its own place and speed; before, one small patch was repeated side by side, which could be seen on wide screens. Snowflakes are uneven and wander as they fall, with now and then a near one out of focus, instead of round dots. On light wallpapers they are soft and blue-grey.
- **Drizzle and hail have a look of their own.** Drizzle is fine, short and slow, and thunderstorms with hail have white stones falling through the rain. Before, they looked like thin rain and like any thunderstorm. **Effect** has a new choice, **Hail**.
- **Lightning is easier to see** (Smooth style): each flash is stronger, and a little bluer on dark wallpapers. It's still one soft glow at a time, at least 6 seconds apart. **Time between flashes** (`WeatherEffectsLightningEvery`) sets how often it flashes, from every 6 to every 60 seconds on average.
- **Rain and thunderstorms take 80 to 90% less CPU**: about 1% of one core while they fall, instead of 7 to 8%. The graphics card now works out where every drop is, and the graphics driver no longer keeps a thread busy. Snow is drawn the same way now and costs about 1% too: until now Windows moved the flakes, which took Overlook no CPU. Overlook also uses 30 to 45 MB more memory while it snows. (Measured against 0.5.1 on an NVIDIA card, on two screens; the full tables are at the end of `docs/DETAILS.md`.)
- **The settings window moves more.** Switches slide, the marker beside the selected page glides to the next one, drop-down lists grow out of their box, and what the mouse is on lights up and fades out again. The live preview's first picture fades in, and **Check for updates** turns into a spinning ring while it checks. Windows' **Animation effects** switch turns all of it off.
- **The screensaver fades in**, in about half a second. Before, the clock appeared all at once, on a black screen. When Windows starts the screensaver by itself, it first switches to an empty dark screen, so you still see a short blink before the fade; started with **Preview**, it fades in over the desktop. Windows' **Animation effects** switch turns the fade off too.
- Settings › About describes Overlook as the README does: a living clock for the Windows 11 desktop. The window's title is just **Overlook** now.
- **Copy report**, on the Debug page (Ctrl+Shift+D in the settings window), also names the graphics cards and their drivers, which helps when rain, snow or hail look wrong.

### Fixed
- **The desktop's mouse and keyboard no longer hitch when a weather effect starts or changes**: about 0.1 s when rain or a thunderstorm began, and 0.1 to 0.5 s each time clouds were drawn anew, depending on the PC and the screen. The pictures are now made in the background.
- **The wallpaper no longer jumps when the screensaver starts**, with `ScreensaverBackground=wallpaper` and a picture taller than the screen's shape, such as a 3:2 photo set to **Fill**. Windows cuts such a picture less at the top than at the bottom; Overlook now cuts it at the same place, also in the settings window's preview and where it judges the text colour.
- Fog no longer turns a dark wallpaper grey (weather effects, both styles). Above the mist, black stays black, which shows most on an OLED screen. Before, a faint pale layer lay over the whole screen; now only light wallpapers have it. The mist on dark wallpapers also lies about a third lower.
- The weather icon and the weather effects change to night at sunset and to day at sunrise, to the minute. Before, they waited for the next weather reading, up to half an hour later.
- Settings could be lost if another program had `Overlook.ini` locked at the moment a setting was changed: the file was then written with that one setting only. Now nothing is written, and the clock keeps its settings and reads the file again as soon as it can. The settings window says so while the file can't be read or saved.
- Settings: a change is no longer lost, with a warning, when another program, such as a virus scanner, happens to have `Overlook.ini` open at that moment. Saving is tried again for up to half a second. And if Windows gives up half way, with the old file already gone, the new one is no longer deleted too.
- **The weather line has the same room at every hour.** It was measured against the time as shown, so with AM/PM it could grow very long, past the edges of a narrow screen, and with a one-digit hour like 9:05 it had so little room that the chance of rain could be left out. It is now measured against `00:00` (`WeatherMaxWidth`), and always ends before the screen's edge.
- The weather line is centred on nights with a waxing moon too. The moon's dark half in front of it took it up to 1 pixel to the right, and much further with a large `WeatherSize`.
- The screensaver starts with the now-playing line in place. Before, the line came in about half a second later, and the clock moved up to make room for it.
- The screensaver no longer ends by itself right after a slow start, when getting the wallpaper and the music ready took more than a second.
- Windows' Screen Saver Settings: **Preview** starts the screensaver at once. Before, Windows waited 2 seconds for the small preview to close.
- The screensaver recovers when Windows' composition device is lost, after a graphics driver reset for example. Before, its clock stopped at the time it showed until the screensaver ended.
- Now playing: a track paused before the clock or the screensaver started shows only for what is left of its time (a minute by default). Before, it showed for a full minute, however long ago it was paused.
- Now playing: a track title or artist with line breaks in it stays on one line, and one over 200 characters is cut. Before, a player or web page that sent hundreds of lines could keep the clock from updating while it played.
- Now playing: if Windows' media controls can't be reached after several tries, the next change of settings or displays tries again. Before, the line stayed away until **Now playing** was switched off and on, or Overlook restarted.
- A wallpaper that can't be read the first time, because it is still being written for example, is tried again a few times. Before, the text colour was judged by the background colour until the wallpaper changed or Overlook restarted.
- Settings: when a monitor is plugged in, unplugged or changed while the window is open, the list of monitors and **Settings for** follow at once. Before, they kept the old ones until something else was changed, and in rare cases the window could crash.
- Settings: a screen reader also says what **Vertical position** and **Wallpaper dimming** need while they are greyed out, as it does for the other settings.
- Settings: **Open folder** always opens the settings folder.
- Settings: with the clocks hidden, the preview on Look and Screensaver follows the wallpaper. Before, it could start on plain grey for up to a minute, and kept the old picture after the wallpaper changed.
- Settings › Screensaver: under *All monitors*, **Wallpaper dimming** can be changed when only some monitors show the wallpaper. Before, it was greyed out, although those monitors use it.
- `Overlook.ini` keeps what you typed:
  - A value that starts and ends with a quote, such as the date format `'Today is' dddd 'the' d'th'`, or that holds a ` ;`, is no longer cut short.
  - Clearing a setting that has a comment after it, such as `WeatherCity=Lisbon ; home`, leaves it empty. Before, "; home" became the city.
  - Characters that don't fit the encoding of a UTF-8 file are kept when a setting is saved. Before, each became a "�".
  - The file can also be UTF-16 BE, or UTF-16 without a byte order mark. Before, such a file was ignored and every setting was at its default.
- A weather reply that places a city outside the globe is refused. Before, weather for the wrong place could show from then on, and Overlook closed if `LogPrivate` was on.
- Weather effects go on when the PC's clock is set back. Before, they stopped until the next weather reading, up to half an hour later.
- Weather effects: running out of memory while clouds, a sun or a moon are painted no longer closes Overlook; the sky stays empty instead.
- A new weather reading is saved with one write to the disk instead of 23.
- **Check for updates** can no longer stay at *Checking…* if the check itself fails unexpectedly.
- With the diagnostic log on and `Overlook.ini` locked for long, the log no longer gets several lines a second.
- **Turning Shadow off now always removes the shadow** (`Shadow=0`). While **Adapt to busy wallpapers** was on, a busy wallpaper brought the shadow back, so the switch could seem to do nothing.
- The small preview in Windows' Screen Saver Settings shows the wallpaper without bars of the background colour above and below it.
- **Backups go on after `Overlook.ini` has been read-only.** Its copy, `Overlook.ini.bak`, became read-only too, so later changes could no longer replace it, and nothing said so. A copy left like that is replaced now.
- **Now playing** no longer cuts a remix or a word that only starts like a credit: `Firestarter (Prodigy Remix)` and `(Feathers)` keep their full title. Credits such as `(feat. …)`, `(prod. by …)` and now also `(produced by …)` still go.
- **The diagnostic log gives away less.** Hidden names are now only numbered (`<private 2>`). Before, each showed its length and a short code, which could be enough to guess a city. If you posted a log from an earlier version and mind that, remove it there.
- A server that answers very slowly can no longer keep the weather or the update check waiting for hours: they give up after about a minute and try again later.
- Assistive tools can't open a list that is switched off, or set a slider to something that isn't a number.

### Security
- DLLs that Windows' own components load while Overlook runs no longer come from Overlook's folder, where a planted file could have been picked up. The ones loaded at start already didn't. **Screen saver settings** opens Windows' `control.exe` by its full path.

### If you used the beta
0.6.0 is 0.6.0-beta.2 with a lighter shadow: it looks the same and takes less CPU and memory. Since 0.6.0-beta.1, a corner clock has a new layout with a bigger time, and it sits closer to the edges of the screen. **Centre** puts the whole clock in the middle, not only the date and time. The rolling, the stronger text, the clearer shadow, the screensaver's own position and the note about hard to read text are new too.

</details>

## [0.6.0-beta.2] - 2026-12-28

The second beta of 0.6.0, with everything planned for it. Your settings carry over, from beta.1 and from 0.5.1.

**Do you have AMD or Intel graphics? Please try rain, snow and hail.** They are drawn in a new way that has only run on NVIDIA cards so far. In Settings › Weather › Effects, turn the effects on and choose each one under **Effect** for a minute. Then [open an issue](https://github.com/wallbangz/Overlook/issues/new) with your graphics card's name and what you saw, also when everything looked right.

Anything else that looks wrong is just as welcome, on any PC.

### New since 0.6.0-beta.1
- **A clock that rolls:** when the minute changes, the old digit rolls up as the new one comes in, like on a counter. The date, the weather and the song do the same. To have the fade back: Settings › Clock › **Changing text**.
- **Easier to read:** a clearer shadow, stronger text by default, and Settings tells you when your text is hard to read on your wallpaper.
- **Corner clocks look better:** the time is bigger, the date, the weather and the song have one line each, and the clock sits closer to the edges.
- **Centre is the centre:** the whole clock is in the middle of the screen now, not only the date and time.
- **The screensaver's clock can have a place of its own**, on each monitor.
- **Nine fixes:** turning Shadow off always works, the wallpaper no longer jumps when the screensaver starts, and more.

Coming from 0.5.1? [The notes of beta.1](https://github.com/wallbangz/Overlook/releases/tag/v0.6.0-beta.1) have the rest: profiles, a sun and a moon, the Paper style, better weather effects and a calmer settings window.

<details>
<summary><b>Every change since 0.6.0-beta.1 in detail</b></summary>

### Added
- **The screensaver's clock can have a place of its own** (Settings › Screensaver › Position, `ScreensaverPosition`), per monitor: top centre, centre or any corner, whatever the desktop clock's position is. Before, it was centred or as on the desktop. Both are still there and nothing changes by itself: **Centre** stays the default.
- **The clock rolls** (Settings › Clock › Changing text, `TransitionStyle`): when the minute changes, the old digit rolls up out of sight as the new one comes in from below, like on a counter. The date, a new song and the part of the weather line that changed do the same. Every clock does this now, also after an update; choose **Fade** and they fade into each other as before. With Windows' **Animation effects** switched off they fade too.
- **Debug page** (Ctrl+Shift+D in Settings): **Fixed time** makes the desktop clocks stand still at a time you type, with the sky and night dimming of that hour and **FAKE TIME** under each clock, and **Play the number change** shows the digits change without waiting for the next minute. **Full weather line** fills the line with made-up weather and every extra, marked **FAKE WEATHER**, and **Moon phase** shows any phase of the moon.

### Changed
- **A clearer shadow** (`ShadowStyle`): a tight dark edge around the letters over a soft glow, each sized to its line. The weather and now-playing lines gain the most, above all on busy wallpapers, where the old single blur spread too thin to help them, and less of the wallpaper around the clock is darkened there. If you changed `ShadowOpacity`, `ShadowBlur` or `ShadowOffsetY`, your shadow stays as it is; `ShadowStyle=single` brings the old one back for everyone else.
- **Your opacity is always used as set.** **Adapt to busy wallpapers** (`AdaptiveLegibility`, on by default) used to make the weather and now-playing lines stronger than their slider said. Now it only strengthens the shadow and picks light or dark text, whichever reads better, and it counts the weather effects' own clouds in front of the wallpaper too (not while Windows' **Animation effects** are off, as there are none then).
- **Settings tells you when text is hard to read** (Settings › Look, under **Opacity**): a note appears when the opacity leaves the clock, or the weather and now-playing lines, too faint on your wallpaper, and says from which value on it is clearer. It is only advice: nothing is changed for you. Text you hide with 0 % gets no note.
- **Stronger text by default**: `Opacity` is 90 instead of 80, `SecondaryOpacity` (the weather and now-playing lines) 80 instead of 70, and `NowPlayingPausedOpacity` 60 instead of 50. If you already have Overlook, the first start after the update brings these values too, in every profile, but only where a value was still the old default. Anything you set yourself stays, and so do the values set for a single monitor. To go back, set the old value again: this happens only once.
- **A corner clock sits closer to the edges** (`Position`): the margin is 6% of the screen's height instead of 9.45%, so 65 px instead of 102 on a 1920 × 1080 screen. In the left corners it still keeps clear of the first column of desktop icons. If you have a corner clock from beta.1, it moves a little.
- **A new layout for a corner clock** (`Position`): the time is a fifth bigger, with more space under it and under the date, and the date, the weather and what is playing are on one line each, all lined up with the screen's edge. Before, the weather stood on two lines beside the time. The line shows the temperature and what is due, such as rain or the sunset; the high and low are left out in the corners.
- **Centre puts the whole clock in the middle of the screen** (`Position=centre`). Before, only the date and time were in the middle, so with the weather and a track under them the clock looked too low.

### Fixed
- **The wallpaper no longer jumps when the screensaver starts**, with `ScreensaverBackground=wallpaper` and a picture taller than the screen's shape, such as a 3:2 photo set to **Fill**. Windows cuts such a picture less at the top than at the bottom; Overlook now cuts it at the same place, also in the settings window's preview and where it judges the text colour.
- **Turning Shadow off now always removes the shadow** (`Shadow=0`). While **Adapt to busy wallpapers** was on, a busy wallpaper brought the shadow back, so the switch could seem to do nothing.
- In a bottom corner, the screensaver's clock no longer jumps when the song's line appears or goes while the clock has drifted close to the screen's edge.
- The small preview in Windows' Screen Saver Settings shows the wallpaper without bars of the background colour above and below it.
- **Backups go on after `Overlook.ini` has been read-only.** Its copy, `Overlook.ini.bak`, became read-only too, so later changes could no longer replace it, and nothing said so. A copy left like that is replaced now.
- **Now playing** no longer cuts a remix or a word that only starts like a credit: `Firestarter (Prodigy Remix)` and `(Feathers)` keep their full title. Credits such as `(feat. …)`, `(prod. by …)` and now also `(produced by …)` still go.
- **The diagnostic log gives away less.** Hidden names are now only numbered (`<private 2>`). Before, each showed its length and a short code, which could be enough to guess a city. If you posted a log from an earlier version and mind that, remove it there.
- A server that answers very slowly can no longer keep the weather or the update check waiting for hours: they give up after about a minute and try again later.
- Assistive tools can't open a list that is switched off, or set a slider to something that isn't a number.

</details>

## [0.6.0-beta.1] - 2026-12-25

A beta of 0.6.0. Your settings from 0.5.1 carry over; some are on another page than before.

**Do you have AMD or Intel graphics? Please try rain, snow and hail.** They are drawn in a new way that has only run on NVIDIA cards so far. In Settings › Weather › Effects, turn the effects on and choose each one under **Effect** for a minute. Then [open an issue](https://github.com/wallbangz/Overlook/issues/new) with your graphics card's name and what you saw, also when everything looked right.

### Highlights
- **Put the clock where you want it:** in any corner or in the centre of the screen, on each monitor.
- **Profiles:** keep several setups and switch between them from the tray menu.
- **Sun and moon:** with weather effects on, clear skies show a soft sun, or the moon in its real phase. You can turn it off.
- **Paper:** a second style for the weather effects, with flat shapes that look cut out of paper.
- **Better weather effects:** rain, snow, drizzle, hail and lightning look more real. Rain takes about a quarter of the CPU it did; snow takes about 40 MB more memory.
- **A centred clock:** the time stays centred under the date at every minute. Its `1` is wider for that.
- **A calmer settings window:** less used settings are folded away, new ones have a **New** label, and one button restores the defaults.
- **A new icon**, and a screensaver that fades in.
- **27 fixes:** the mouse no longer hitches when effects start, fog no longer greys dark wallpapers, day turns to night right at sunset, and more.

<details>
<summary><b>Every change in detail</b></summary>

### Added
- **The clock can sit in a corner or in the centre of the screen** (Settings › Look › Position, `Position`), per monitor. In a corner it is smaller, with the weather on two lines beside the time and the date under it, and in the bottom ones it stays clear of the taskbar. The time doesn't move when the weather or a track comes or goes. While the clock is in the top right corner, the weather effects' sun and moon are in the top left one. **Top centre**, where it has always been, stays the default.
- **Profiles** (Settings › General, `Profile`): keep several setups and switch between them there or from the tray menu. A profile holds the Clock, Look, Weather, Now playing and Screensaver settings for every monitor; what is on General stays the same. Your settings until now are the profile *Default*, and a new one starts as a copy of the one in use.
- **A sun on clear days, and a moon on clear nights** (Settings › Weather › Effects, `WeatherEffectsSun`): a soft sun with short, faint beams in the top right corner. Its beams turn a little as the minute changes and then rest, so a clear day still costs almost nothing. At night, a moon with a soft glow, among stars, in its real phase and with its real face, drawn from NASA's map of it. In the Paper style it glows on two round sheets of paper. On by default when weather effects are on; turn off **Sun and moon** to keep clear skies empty, as before. **Effect** can also show the sun or the moon whatever the weather and the hour.
- **A second style for the weather effects: Paper** (Settings › Weather › Effects › Style, `WeatherEffectsStyle`): flat shapes that look cut out of paper, in the wallpaper's own tones. Clouds, rain, snow, sleet, fog and a lightning bolt, a sun and a moon. **Smooth**, the style until now, stays the default.
- **Restore default settings** (Settings › General): one button puts every setting back as on first install, for all monitors. It asks first and keeps your settings as a profile called *Before restore*, and **Undo changes** brings them back while the window is open.
- **New settings are easy to find after an update.** Each has a small green **New** label in the settings window until you use it once, and the pages and closed cards that lead to one say how many are inside. **Mark all as seen**, beside a page's title, takes them all away. A first install shows none.

### Changed
- **The time no longer looks off centre.** Its colon stays exactly under the middle of the date at every minute, and both ends of the time are now nearly the same distance from it. For that the time uses the font's equal-width digits, whose `1` is wider and has a foot; the narrow `1` pushed times like 11:44 or 04:11 up to 50 px to one side. This is how every clock looks now, so the settings for it are gone: **Fixed-width digits** (`FixedDigits`), `CentreOn` and `OpticalCentring`. An `Overlook.ini` that still has them is fine; they are ignored.
- **The weather line is easier to read on a busy day.** Each icon sits closer to its own number and a little further from the one before it. In the 12-hour format the rain hour is shorter: `60% at 3 PM` instead of `60% at 3:00 PM`.
- **Overlook has a new icon**: a clock rising behind a hill. It fills its space on the taskbar like other apps' icons and is drawn for every usual display scaling, so it stays sharp. The tray icon shows the same clock and hill in white or black, to match the taskbar.
- **The settings window is calmer.** Every setting is still there, with the same name and value, but each card now shows its main setting and keeps the less used ones inside, behind a chevron; the line under its title says how they are set. With one monitor chosen under **Settings for**, settings that are shared by all have an *All monitors* tag, and a closed card names what that monitor has its own value for. The links to Windows' own settings are one line at the bottom of a page.
- **Some settings moved.** A new **General** page has what is the same on every monitor: which monitors show a clock, Start with Windows, updates and the diagnostic log. **Night dimming** and **Pixel shift** are on Look, **Minute transition** is on Clock, and the Monitors page is gone.
- **Rain and snow look like the real thing** (Smooth style). Every drop and flake now has its own place and speed; before, one small patch was repeated side by side, which could be seen on wide screens. Snowflakes are uneven and wander as they fall, with now and then a near one out of focus, instead of round dots. On light wallpapers they are soft and blue-grey.
- **Drizzle and hail have a look of their own.** Drizzle is fine, short and slow, and thunderstorms with hail have white stones falling through the rain. Before, they looked like thin rain and like any thunderstorm. **Effect** has a new choice, **Hail**.
- **Lightning is easier to see** (Smooth style): each flash is stronger, and a little bluer on dark wallpapers. It's still one soft glow at a time, at least 6 seconds apart. **Time between flashes** (`WeatherEffectsLightningEvery`) sets how often it flashes, from every 6 to every 60 seconds on average.
- **Rain and thunderstorms take about a quarter of the CPU they did**: about 1% of one core while they fall, instead of 4 to 5%. The graphics card now works out where every drop is, and the graphics driver no longer keeps a thread busy. Snow is drawn the same way now and costs about 1% too: until now Windows moved the flakes, which took Overlook no CPU but gave Windows more to do. Overlook also uses about 40 MB more memory while it snows. (Measured against 0.5.1 on an NVIDIA card; the full table is at the end of `docs/DETAILS.md`.)
- **The settings window moves more.** Switches slide, the marker beside the selected page glides to the next one, drop-down lists grow out of their box, and what the mouse is on lights up and fades out again. The live preview's first picture fades in, and **Check for updates** turns into a spinning ring while it checks. Windows' **Animation effects** switch turns all of it off.
- **The screensaver fades in**, in about half a second. Before, the clock appeared all at once, on a black screen. When Windows starts the screensaver by itself, it first switches to an empty dark screen, so you still see a short blink before the fade; started with **Preview**, it fades in over the desktop. Windows' **Animation effects** switch turns the fade off too.
- Settings › About describes Overlook as the README does: a living clock for the Windows 11 desktop. The window's title is just **Overlook** now.
- **Copy report**, on the Debug page (Ctrl+Shift+D in the settings window), also names the graphics cards and their drivers, which helps when rain, snow or hail look wrong.

### Fixed
- **The desktop's mouse and keyboard no longer hitch when a weather effect starts or changes**: about 0.1 s when rain or a thunderstorm began, and 0.1 to 0.5 s each time clouds were drawn anew, depending on the PC and the screen. The pictures are now made in the background.
- Fog no longer turns a dark wallpaper grey (weather effects, both styles). Above the mist, black stays black, which shows most on an OLED screen. Before, a faint pale layer lay over the whole screen; now only light wallpapers have it. The mist on dark wallpapers also lies about a third lower.
- The weather icon and the weather effects change to night at sunset and to day at sunrise, to the minute. Before, they waited for the next weather reading, up to half an hour later.
- Settings could be lost if another program had `Overlook.ini` locked at the moment a setting was changed: the file was then written with that one setting only. Now nothing is written, and the clock keeps its settings and reads the file again as soon as it can. The settings window says so while the file can't be read or saved.
- Settings: a change is no longer lost, with a warning, when another program, such as a virus scanner, happens to have `Overlook.ini` open at that moment. Saving is tried again for up to half a second. And if Windows gives up half way, with the old file already gone, the new one is no longer deleted too.
- **The weather line has the same room at every hour.** It was measured against the time as shown, so with AM/PM it could grow very long, past the edges of a narrow screen, and with a one-digit hour like 9:05 it had so little room that the chance of rain could be left out. It is now measured against `00:00` (`WeatherMaxWidth`), and always ends before the screen's edge.
- The weather line is centred on nights with a waxing moon too. The moon's dark half in front of it took it up to 1 pixel to the right, and much further with a large `WeatherSize`.
- The screensaver starts with the now-playing line in place. Before, the line came in about half a second later, and the clock moved up to make room for it.
- The screensaver no longer ends by itself right after a slow start, when getting the wallpaper and the music ready took more than a second.
- Windows' Screen Saver Settings: **Preview** starts the screensaver at once. Before, Windows waited 2 seconds for the small preview to close.
- The screensaver recovers when Windows' composition device is lost, after a graphics driver reset for example. Before, its clock stopped at the time it showed until the screensaver ended.
- Now playing: a track paused before the clock or the screensaver started shows only for what is left of its time (a minute by default). Before, it showed for a full minute, however long ago it was paused.
- Now playing: a track title or artist with line breaks in it stays on one line, and one over 200 characters is cut. Before, a player or web page that sent hundreds of lines could keep the clock from updating while it played.
- Now playing: if Windows' media controls can't be reached after several tries, the next change of settings or displays tries again. Before, the line stayed away until **Now playing** was switched off and on, or Overlook restarted.
- A wallpaper that can't be read the first time, because it is still being written for example, is tried again a few times. Before, the text colour was judged by the background colour until the wallpaper changed or Overlook restarted.
- Settings: when a monitor is plugged in, unplugged or changed while the window is open, the list of monitors and **Settings for** follow at once. Before, they kept the old ones until something else was changed, and in rare cases the window could crash.
- Settings: a screen reader also says what **Vertical position** and **Wallpaper dimming** need while they are greyed out, as it does for the other settings.
- Settings: **Open folder** always opens the settings folder.
- Settings: with the clocks hidden, the preview on Look and Screensaver follows the wallpaper. Before, it could start on plain grey for up to a minute, and kept the old picture after the wallpaper changed.
- Settings › Screensaver: under *All monitors*, **Wallpaper dimming** can be changed when only some monitors show the wallpaper. Before, it was greyed out, although those monitors use it.
- `Overlook.ini` keeps what you typed:
  - A value that starts and ends with a quote, such as the date format `'Today is' dddd 'the' d'th'`, or that holds a ` ;`, is no longer cut short.
  - Clearing a setting that has a comment after it, such as `WeatherCity=Lisbon ; home`, leaves it empty. Before, "; home" became the city.
  - Characters that don't fit the encoding of a UTF-8 file are kept when a setting is saved. Before, each became a "�".
  - The file can also be UTF-16 BE, or UTF-16 without a byte order mark. Before, such a file was ignored and every setting was at its default.
- A weather reply that places a city outside the globe is refused. Before, weather for the wrong place could show from then on, and Overlook closed if `LogPrivate` was on.
- Weather effects go on when the PC's clock is set back. Before, they stopped until the next weather reading, up to half an hour later.
- Weather effects: running out of memory while clouds, a sun or a moon are painted no longer closes Overlook; the sky stays empty instead.
- A new weather reading is saved with one write to the disk instead of 23.
- **Check for updates** can no longer stay at *Checking…* if the check itself fails unexpectedly.
- With the diagnostic log on and `Overlook.ini` locked for long, the log no longer gets several lines a second.

### Security
- DLLs that Windows' own components load while Overlook runs no longer come from Overlook's folder, where a planted file could have been picked up. The ones loaded at start already didn't. **Screen saver settings** opens Windows' `control.exe` by its full path.

### Testing on AMD or Intel graphics
In Settings › Weather › Effects, turn the effects on, set **Effect** to **Rain**, **Snow** and **Hail** for a minute each, then back to **The real weather**. [Open an issue](https://github.com/wallbangz/Overlook/issues/new) with the name of your graphics card and what you saw, also when everything looked right. If something is wrong, add a screenshot and what **Copy report** gives (Ctrl+Shift+D in the settings window, then the Debug page).

</details>

## [0.5.1] - 2026-12-24

Small changes from the first feedback on 0.5.0. Existing `Overlook.ini` files keep working.

### Added
- **Choose what the now-playing line shows** (`NowPlayingText`; Settings › Now playing › **What it shows**): the song then the artist, the artist then the song, or only one of them. (#9, thanks @klevb42)
- **Choose how wide the now-playing line may get** (`NowPlayingMaxWidth`; **Maximum width**), for long titles. The normal width is as before, and the line never runs off the screen. (#9)
- **The weather line can leave out the high and low** (`HighLow`, on by default; Settings › Weather › Weather line › **High and low**), for just the temperature now and the extras you keep.

### Changed
- **Now playing says the song first, then the artist**, so a long list of artists no longer cuts off the song title. To go back, set **What it shows** to **Artist, then song**. (#9)
- **A forced weather effect no longer keeps a yellow label on the clock.** A calmer one, such as RAIN, ALWAYS ON, shows for 10 seconds when you pick the effect and each time Overlook starts. After that the tray menu says it: **Always rain (click to stop)** goes back to the real weather.

## [0.5.0] - 2026-12-23

A screensaver, a restyled settings window, and weather effects that look better and cost less. Existing `Overlook.ini` files keep working, and nothing new turns itself on; only a clock on a portrait monitor moves (see Fixed). The beta sections below list each step in detail.

### Added
- **Screensaver** (Settings › Screensaver › **Use as screensaver…**): your clock with the weather line and now playing, on a black screen or on each monitor's own wallpaper, darkened. It drifts slowly to spare OLED screens, and any key, click or mouse move ends it. Tick **On resume, display logon screen** in Windows' Screen Saver Settings to have the PC lock when it ends.
  - The page also sets how much the wallpaper is darkened, where the clock sits, how it moves and how often, and whether monitors with a hidden desktop clock show it.
  - It is a copy of `Overlook.exe` named `Overlook.scr`, kept in the settings folder and refreshed after an update, so it also works when Overlook is under `C:\Program Files`. (#7, thanks @tjsuominen)
- **Fixed-width digits** (`FixedDigits`, off by default; Settings › Clock): every digit of the time takes the same width, so the time no longer shifts sideways as digits change, and the colon of a time like 07:05 stays exactly under the middle of the date.
- `Overlook.exe --settings-shot <folder>` renders every page of the settings window to PNGs, with made-up content (for checking and for the docs).

### Changed
- **The settings window has a new look**: Windows 11's Mica backdrop, an icon on each card, cards that open to show the settings that depend on them, and pages that slide in as in Windows' own Settings. Look and Screensaver start with a live preview of the clock over your wallpaper. The weather line and the weather effects each have a page of their own under Weather, and **Related settings** cards open Windows' own pages.
- **Clouds and fog look like the real thing.** Clouds, also those over rain, snow and storms, are soft cumulus with frayed outlines, bright tops and grey bases instead of overlapping discs. Fog is two wispy layers of mist that drift at different speeds.
- **Weather effects use much less GPU.** Each cloud is one picture instead of dozens of discs. Rain is drawn 60 times a second as one layer instead of three moved at the display's refresh rate, which saved about 5 W on a 240 Hz monitor; it costs a few percent of one CPU core while it rains, and the streaks look a little softer. Behind a maximised window an effect is kept and fades back in, instead of being built again.
- **A forced effect says so.** While Weather › Effects › Effect is set to one effect instead of the real weather, the clock shows a small label under its text, such as THUNDERSTORM FORCED. On the hidden Debug page, **Simulate weather** now wins over it.
- **The tray menu is shorter**: Hide clocks and the monitor checkboxes, Settings…, Refresh weather and Exit, drawn in the Windows 11 style. **Start with Windows**, **Open folder** and the settings file are in the settings window, and **Reload settings** is gone, because saved edits already apply by themselves.
- The clock reads the wallpaper on a thread of its own. Before, decoding a large picture (0.1 to 0.2 s for an 8K one) or a slow answer from Explorer could hold up the desktop's mouse and keyboard for that long.
- Less work in the background: a settings change no longer decodes every wallpaper again, and with weather effects on, a clear day no longer wakes Overlook for every window change.

### Fixed
- **On a portrait monitor the clock sits as far from the top as on a landscape one of the same size**, instead of almost twice as far down. `VerticalPosition` is now a percentage of the monitor's shorter side. Landscape monitors are unchanged; if you had set `VerticalPosition` for a portrait monitor, you may need to raise it.
- Overlook could crash when its settings window was closed while a screen reader, or another program that uses UI Automation, was reading it.
- After a display change (a monitor unplugged, or Win+P), another monitor's clock no longer shows for a moment in the wrong place, size and colour.
- Changing the scale of a monitor other than the main one resizes its clock within a minute, instead of keeping the old size until something else redraws it.
- With the wallpaper set to **Solid color**, the text colour follows that colour, not the last picture Windows left behind.
- If Windows' composition device stops working, the clocks are rebuilt within a minute instead of freezing.
- Exiting no longer risks a crash while a weather fetch or an update check is still running.
- A weather refresh asked for while another is running (a new city, °F, **Refresh weather**) is no longer dropped.
- Now playing: titles with brackets inside brackets, such as `(feat. … (Remix))`, no longer keep a stray `)`, and a `(feat. …)` inside a kept group, such as `(Live (feat. …))`, is removed.
- A settings save that Windows interrupts half way (another program holding the file) no longer leaves `Overlook.ini` missing.
- An `Overlook.ini` in the ANSI code page keeps characters that code page can't hold (a city name in another script, say): it is saved as UTF-8 instead of turning them into `?`.
- When the settings folder can no longer be watched, Overlook stops watching it instead of using a whole CPU core.
- `Monitor=` and `[Monitor …]` sections pick the monitor whose name matches in full before one whose name merely contains it.
- Switching `UpdateChannel` from `beta` back to `stable` no longer offers the beta release seen before.

### Accessibility
- Settings window: screen readers read the items of open lists, the card a link belongs to, a monitor's own values, page and section changes, and sliders with their unit. **Reset** follows its setting in the Tab order.

## [0.5.0-beta.3] - 2026-12-22

A third beta of 0.5.0: clouds and fog that look like the real thing, and two fixes for rare stalls and a crash. Settings from 0.4.0 and the earlier 0.5.0 betas carry over unchanged.

### Changed
- **Clouds look like clouds.** The weather effects' clouds, also those over rain, snow and storms, are now soft cumulus with frayed outlines, bright tops and grey, flattish bases. Before, the separate round discs each was made of could be seen, most of all on a black wallpaper. They are still drawn once and then only moved by Windows.
- **Fog looks like fog.** The mist low on the screen is now two uneven, wispy layers that drift at different speeds, instead of soft ovals that could be told apart. On light wallpapers it is paler.

### Fixed
- When Explorer can't say which wallpaper a monitor shows, the clock no longer holds up the desktop's mouse and keyboard for up to 1.5 seconds each time it redraws. It waits at most once for each monitor, and takes the right text colour when the answer comes.
- Overlook could crash, or hold up the desktop for 3 seconds, if the graphics driver stopped responding while a rain or thunderstorm effect was being removed.

## [0.5.0-beta.2] - 2026-12-21

A second beta of 0.5.0: fixes for the screensaver, and a switch that keeps the clock centred. Settings from 0.4.0 and 0.5.0-beta.1 carry over unchanged.

### Added
- **Fixed-width digits** (Settings › Clock, `FixedDigits`, off by default; per monitor): every digit of the time takes the same width, so the time no longer shifts sideways as digits change, and the colon of a time like 07:05 stays exactly under the middle of the date. A `1` then has more room around it.

### Changed
- The clock reads and decodes the wallpaper on a thread of its own. Before, decoding a large picture (0.1 to 0.2 s for an 8K one) or a slow answer from Explorer could hold up the desktop's mouse and keyboard for that long, since the clock's windows live inside the desktop. Two monitors showing the same picture now decode it once.

### Fixed
- `--preview` no longer crashes as it exits (its PNGs were written, but it ended with an error code).
- After a display change (a monitor unplugged, or Win+P), another monitor's clock no longer shows for a moment in the wrong place, size and colour.
- The screensaver's now-playing line listens to the same apps as the desktop clock (`NowPlayingApps`). Before, it showed any app, a video in a browser included.
- **Use as screensaver…** works when Overlook is in a folder that can't be written, such as under `C:\Program Files`. `Overlook.scr` then goes in `%APPDATA%\Overlook`, where the settings already are, and is refreshed from there after an update. (#7, thanks @tjsuominen)
- The screensaver keeps its weather up to date: it takes over each new reading the clock fetches, and fetches one itself when no clock has for 35 minutes. Before, it kept the reading it started with, and the weather line went away once that was 3 hours old.
- The screensaver follows display changes. When a monitor was reconnected, or changed its resolution or scale, while it ran, part of the desktop could show and the clock could be the wrong size or in the wrong place.

## [0.5.0-beta.1] - 2026-12-04

A beta of the screensaver and the restyled settings window. Settings from 0.4.0 carry over unchanged.

### Added
- **Screensaver** (first version): a copy of `Overlook.exe` named `Overlook.scr`, in the same folder, is a Windows screensaver. Settings > Screensaver has a **Use as screensaver…** button that makes the copy and opens Screen Saver Settings with Overlook selected (or right-click `Overlook.scr` and choose **Install**). An `Overlook.scr` beside the exe is refreshed from it when the clock starts, so it stays current after an update. It shows the clock on a black screen (or, with `ScreensaverBackground=wallpaper`, on each monitor's own wallpaper, darkened by `ScreensaverWallpaperDim`, default 50%; Settings > Screensaver) with your settings, centred (or, with `ScreensaverPosition=desktop`, where the desktop clock sits), drifting slowly up, down and sideways to spare OLED screens (`ScreensaverDrift`: only up and down, or still; a step every `ScreensaverDriftMinutes`, default 5), with the weather line and now playing. Monitors whose desktop clock is hidden show it too, unless `ScreensaverHiddenMonitors=0` (Settings > Screensaver > Clock on hidden monitors) leaves them black. Any key, click or mouse move ends it. Tick **On resume, display logon screen** in Screen Saver Settings to have Windows lock the PC when it ends. While it runs, or any other screensaver, the desktop clock's weather effects pause.
- `Overlook.exe --settings-shot <folder> [--light] [--wallpaper <image>]` renders every page of the settings window to PNGs, with made-up content, without a window or a running clock (for checking and for the docs).

### Changed
- **The settings window has a new look.** On Windows 11 it uses the Mica backdrop (solid when transparency effects are off, and in high contrast). Each card has an icon, and a card with dependent settings opens to show them (a switch or list with its settings under it). Weather effects have their own page under Weather (**Weather › Effects**): go back with its title, Alt+Left, Backspace, Esc or the mouse back button. Look and Screensaver show a live preview of the clock over the monitor's wallpaper at the top (weather effects are not drawn in it). **Related settings** cards open Windows' own pages (background, colours, display, screen saver, lock screen, power, animation effects). When a monitor has its own value, a line under the setting's card says so, with **Reset** after it (and under *All monitors*, **Use for all**). Links and the green accent are darker in light mode for contrast.

- **The tray menu is shorter**: Hide clocks and the monitor checkboxes, Settings…, Refresh weather and Exit. **Edit settings file**, **Open folder** and **Start with Windows** moved out of it (they are in the settings window: **More settings in Overlook.ini**, Settings › About and Settings › Clock), and **Reload settings** is gone because saved .ini edits already apply by themselves. A monitor's resolution is shown only when two monitors share a name. Its rows are roomier, drawn in the Windows 11 style (a rounded highlight) in the taskbar's light or dark theme. Nothing in `Overlook.ini` changes.
- **Weather effects use much less GPU.** Each cloud (also the clouds over rain, snow and storms) is drawn once as one picture instead of as dozens of overlapping soft discs, so Windows composes a few dozen images per frame rather than hundreds. Behind a maximised window an effect is now kept and fades back in when the window goes, instead of being freed and built again each time.
- **A forced effect says so.** While Weather › Effects › Effect is set to one effect instead of the real weather, the clock shows a pill under its text, in the style of the DEBUG MODE badge (such as THUNDERSTORM FORCED), and the settings window shows a caution box under Effect. On the Debug page, the same box points to Weather › Effects while Simulate weather is on The real weather.
- **The debug menu's Simulate weather now wins over a forced effect** (it used to be the other way round, so picking a weather there did nothing while an effect was forced).
- **Show the weather line opens its own page** (Weather › Weather line), like Weather effects, instead of dropping down: both cards on the Weather page now work the same way.
- **Rain and thunderstorms use about 5 W less GPU power.** The three layers of rain streaks are now drawn by Overlook as one layer, 60 times a second, on the GPU at half resolution, instead of three full-screen layers moved by Windows at the display's refresh rate (240 times a second on a fast monitor). This costs a few percent of one CPU core while it rains, and the streaks look a little softer. Drawing stops while the effect is paused or hidden.
- Changing a setting no longer decodes every monitor's wallpaper again, and the clock asks Windows which wallpaper is shown only when it may have changed (and every few minutes) instead of several times a minute.
- One settings change reads `Overlook.ini` and lists the monitors once or twice instead of about eight times.
- With weather effects on, Overlook watches windows and power only while the sky has an effect: on a clear day it no longer wakes for every window change. Now playing updates as soon as the app answers (it used to wait up to 50 ms more), and the update check wakes when a check falls due instead of every hour.
- Screensaver: about 33 MB less memory per 4K monitor (no GDI copy of each full-screen window), and a wallpaper backdrop that needs no resizing is drawn as a plain copy.
- **The settings window animates its pages** like Windows' own Settings: a new page's content slides in and fades in (up from below for a page in the left list, from the right into a sub-page such as **Weather › Effects**, from the left going back). It follows Windows' **Animation effects** switch.
- Settings: clicking the **Show the weather line** or **Weather effects** card opens its sub-page, as in Windows' own Settings; only the switch itself turns it on or off (a click beside the switch used to toggle it).

### Fixed
- On a portrait monitor the clock sits as far from the top as on a landscape one of the same size. `VerticalPosition` is now a percentage of the monitor's shorter side (its width on a portrait monitor) rather than always its height, which put the clock almost twice as far down. Landscape monitors are unchanged; a portrait monitor with its own `VerticalPosition` may need it raised.
- Now playing: a track title with brackets inside brackets, such as `(feat. … (Remix))`, no longer keeps a stray `)`, and a `(feat. …)` inside a kept group, such as `(Live (feat. …))`, is removed.
- Weather: a refresh asked for while a reading is being fetched (a new city, °F, rain hours, Refresh weather) is no longer dropped; it runs as soon as the current fetch ends.
- A wallpaper set to **Solid color** is no longer judged by the last picture Windows left behind, so the clock's text colour follows the solid colour.
- Changing the scale of a monitor other than the main one now resizes its clock within a minute, instead of keeping the old size until something else redraws it.
- If the composition device stops working, the clocks are rebuilt within a minute instead of freezing.
- When the settings folder can no longer be watched, Overlook stops watching it instead of using a CPU core.
- Exiting no longer risks a crash from background work (a weather fetch, an update check) still running.
- An `Overlook.ini` saved by an older editor in the ANSI code page keeps characters the code page can't hold (a city name in another script, say): the file is saved as UTF-8 instead of turning them into `?`.
- A settings save interrupted half way by Windows (another program holding the file) no longer leaves `Overlook.ini` missing.
- `Monitor=` and `[Monitor …]` sections pick the monitor whose name matches in full before one whose name merely contains it.
- Switching `UpdateChannel` from `beta` back to `stable` no longer offers the beta release seen before; the stable channel is checked afresh.

### Accessibility
- Settings window: open drop-down lists are read by screen readers, links are named after their card, a monitor's own values are announced, **Reset** follows its setting in the Tab order, page and section changes are announced, and sliders read their value with its unit.

## [0.4.0] - 2026-12-03

Weather effects, Remote Desktop support, a diagnostic log, and security and settings fixes. Existing `Overlook.ini` files keep working; everything new is off by default. The beta sections below list each step in detail.

### Added
- **Weather effects** (`WeatherEffects`, off by default; Settings › Weather): soft clouds, fog, rain, freezing rain and sleet, thunderstorms with lightning glows, and snow drift over the wallpaper, below the clock and icons. They follow the current weather and wind, are fainter and bluer at night, and are animated by Windows, so Overlook uses almost no CPU while they run. Choose the real weather or one effect, the opacity, and whether lightning shows. They need a weather city. A clear sky has no effect.
- Effects pause behind maximised or full-screen windows, on battery (unless **Run on battery** is on), in Energy Saver, with Windows animations turned off, while the screen is off or locked, and in Remote Desktop sessions (unless **Run over Remote Desktop**, `WeatherEffectsOverRemote`, is on).
- **Troubleshooting** on the About page: a diagnostic log, with place names, wallpaper names and track titles masked unless **Include private details** is on. **Ctrl+Shift+D** in the settings window opens a hidden **Debug** page for simulating any weather and copying a report for an issue.

### Changed
- The log carries the full date on each line, starts with the version, Windows build and monitors, and rolls over to `Overlook.log.1` at 1 MB.
- Settings window: Time size, Date size, Opacity and Night opacity have subtitles, like the other sliders.

### Security
- When an update is offered, the About page shows the SHA-256 of its `Overlook.zip` as GitHub reports it, with **Copy**, so a download can be checked with `Get-FileHash`.
- The update check only opens links into the project's own GitHub pages, and ignores release tags with a pre-release part over 32 characters (one could close Overlook when the update notification showed).
- Windows DLLs that Overlook needs at start-up load only from System32, and the exe is built with the compiler's extra security checks and marked compatible with CET shadow stacks.
- Weather and update-check replies are read more defensively: out-of-range numbers are clamped, and oversized replies are rejected. `nan` or `inf` in `Overlook.ini` counts as missing, and `HorizontalOffset` is limited to ±10000.

### Fixed
- **The clock didn't show over Remote Desktop** when the computer's own screen was off.
- **Settings window: app-wide settings (weather city, now-playing apps, update check, diagnostic log) were greyed out** whenever a monitor was chosen under **Settings for**. They can now be changed in any scope and still apply to every monitor. (#1, thanks @tjsuominen)
- When the settings live in `%APPDATA%\Overlook` because Overlook's folder is read-only, Settings › About says so: an `Overlook.ini` beside the exe is only copied there once, so later edits to it aren't read. (#1, thanks @tjsuominen)
- A media app that stops responding can no longer freeze the desktop when now playing is turned off or Overlook exits.
- Windows before 24H2: the once-a-minute desktop check no longer asks Explorer to split off the wallpaper layer every time, which could hold the desktop up for a few seconds.
- An `Overlook.ini` saved as UTF-8 is read correctly (accented city names, and the first section after a BOM), and the tray menu saves into it the way the settings window does.
- A new `Overlook.ini` lists every key with its comment, including the new ones.
- Settings window, for a monitor chosen under **Settings for**: closing a list on the item already chosen, or picking the same colour, no longer saves that value for the monitor, and an empty value in its `[Monitor ...]` section shows the value the clock uses.
- Settings window, under **All monitors**: rows that depend on a switch (Show AM/PM, Night opacity, the weather extras) are no longer greyed out when a monitor turns that switch on for itself.
- Settings window: a slider change made just before switching **Settings for** is saved for the scope it was made in, **Undo changes** right after moving a slider no longer writes it back, and a value in `Overlook.ini` past a slider's end is shown as it is.
- `Overlook.exe --settings` brings an open settings window to the monitor with the mouse, and `--exit` waits until the clock has closed, so a launch right after it isn't lost.

## [0.4.0-beta.5] - 2026-12-01

A beta with fixes from a review of the settings window; settings and the ini work as in beta.4.

### Fixed
- Settings window, for a monitor chosen under **Settings for**: closing a list on the item already chosen (with Enter, Tab or a click), or picking the same colour, no longer saves that value for the monitor. Before, later changes under **All monitors** stopped reaching it.
- Settings window: a slider change made just before switching **Settings for** is saved for the scope it was made in, and **Undo changes** right after moving a slider no longer writes the change back.
- Settings window, under **All monitors**: rows that depend on a switch (the weather-effect rows, Show AM/PM, Night opacity, the weather extras) are no longer greyed out when a monitor turns that switch on for itself, since that monitor uses them. With debug mode's **Effects on every monitor** on, the effect rows stay available too.
- Settings window: an empty number or switch in a `[Monitor ...]` section now shows the value the clock uses (the `[Clock]` one) instead of the built-in default.
- Settings window: when the focused row goes away (a monitor unplugged), focus moves to the page's name in the left pane instead of a button on another page.
- `Overlook.exe --settings` brings an open settings window to the monitor with the mouse, and opens on the window in front's monitor if the mouse position can't be read. `--exit` now waits until the clock has closed, so `--exit` followed by a new launch no longer loses the new launch.

### Changed
- Settings window: on the Weather page, **Show** is now **Effect**, and its subtitle says it stays until set back to the real weather. Time size, Date size, Opacity and Night opacity now have subtitles, like the other sliders.

## [0.4.0-beta.4] - 2026-12-01

A beta with fixes for the settings window and the settings file, and no more waiting on a media app that stops responding; settings and the ini work as in beta.3.

### Fixed
- **Settings window: the weather city, now-playing apps, the update check and the diagnostic log were greyed out** whenever a monitor was chosen under **Settings for**, which is easy to do with a single monitor. These app-wide settings can now be changed from any monitor; they still apply to every monitor and are saved in `[Clock]`. (#1, thanks @tjsuominen)
- When Overlook's folder is read-only and its settings live in `%APPDATA%\Overlook`, Settings › About now says so under **Settings and logs**: an `Overlook.ini` beside `Overlook.exe` is only copied there the first time, so later edits to it (such as `UpdateChannel=beta`) aren't read. The log's start header notes it too. (#1, thanks @tjsuominen)
- A media app that stops responding can no longer freeze the desktop when now playing is turned off or Overlook exits, or stop the now-playing line from updating: Overlook waits at most 2 s for a media app's answer and 1 s for its now-playing thread to stop.
- Windows before 24H2: the once-a-minute desktop check no longer asks Explorer to split off the wallpaper layer every time, which could hold the desktop up for a few seconds each minute while Explorer was busy. It asks only when that layer is missing.
- An `Overlook.ini` saved as UTF-8 is now read correctly: accented values such as `WeatherCity=São Paulo` no longer come out garbled, and with a UTF-8 BOM the settings in the first section (normally `[Clock]`) are no longer ignored. The settings window already read these files; the clock now reads them the same way.
- The tray menu's **Hide clocks**, per-monitor checkboxes and **Start with Windows** now save into `Overlook.ini` the way the settings window does: in a UTF-8 file they no longer add a second `[Clock]` section (with a BOM) or write a monitor name in another encoding.
- A new `Overlook.ini` now also lists `WeatherEffectsOnBattery`, `WeatherEffectsOverRemote` and `LogPrivate` with their comments, and names them among the keys a `[Monitor ...]` section can't override. Existing files are not changed.
- Settings window: a slider now shows the value the clock uses when `Overlook.ini` holds one past the slider's end (for example `TimeSize=500`, beyond the slider's 400), instead of the slider's end. The thumb waits at the end, and the arrow keys step from the real value, so one key press no longer jumps it to the slider's end.

## [0.4.0-beta.3] - 2026-11-28

A beta with Remote Desktop support and security and robustness fixes; settings and the ini work as in beta.2.

### Added
- **Run over Remote Desktop** (`WeatherEffectsOverRemote`, off by default; Settings › Weather): weather effects keep playing in a Remote Desktop session instead of pausing.

### Security
- When an update is offered, the About page shows the SHA-256 of its `Overlook.zip` as GitHub reports it, with **Copy**, so a download can be checked with `Get-FileHash`.
- The update check only opens links into the project's own GitHub pages (`github.com/wallbangz/Overlook/`), not any github.com address.
- Windows DLLs that Overlook needs at start-up now load only from System32, so a DLL of the same name next to `Overlook.exe` (for example in Downloads) is never loaded instead. The exe is also built with the compiler's extra security checks and marked compatible with CET shadow stacks.

### Fixed
- **The clock didn't show over Remote Desktop** when the computer's own screen was off: it took the screen being off as a reason to pause. In a remote session that state is now ignored.
- A release with a very long version tag no longer closes Overlook when the update notification shows; the notification title is cut short instead. Such tags (a pre-release part over 32 characters) are now ignored by the update check. The effects report from the Debug page no longer closes Overlook when `WeatherEffectsForce` holds a long value.
- A number written as `nan` or `inf` in `Overlook.ini` now counts as missing (the default is used) instead of reaching the drawing code, and `HorizontalOffset` is limited to ±10000.
- Weather and update-check replies are read more defensively: out-of-range numbers are clamped before use, and a reply over 1 MB or with more than 200,000 JSON values is rejected.

## [0.4.0-beta.2] - 2026-11-26

A beta with the 0.3.2 fix; the weather effects are as in beta.1.

### Fixed
- **Settings weren't kept when Overlook was in a read-only folder** such as `C:\Program Files`. When the exe's folder can't be written, the settings, log and caches now go to `%APPDATA%\Overlook`, and **Open folder** and **Open log folder** open it (from 0.3.2; #2, thanks @tjsuominen).

## [0.3.2] - 2026-11-26

### Fixed
- **Settings weren't kept when Overlook was in a read-only folder** such as `C:\Program Files`: no `Overlook.ini` was created, the settings window couldn't save, and **Edit settings file** did nothing. Overlook still keeps its files beside the exe when it can. When that folder can't be written, it now uses `%APPDATA%\Overlook`, copying an `Overlook.ini` found beside the exe there once. **Open folder** opens whichever folder is in use. (#2, thanks @tjsuominen)

## [0.4.0-beta.1] - 2026-11-25

A beta for trying the weather effects; settings and the ini work as in 0.3.1.

### Added
- **Weather effects** (`WeatherEffects`, off by default; Settings › Weather): soft clouds, fog, rain, freezing rain and sleet, thunderstorms with lightning glows, and snow drift over the wallpaper, below the clock and icons. They follow the current weather and wind, are fainter and bluer at night, and are animated by Windows, so Overlook uses almost no CPU while they run. Choose the real weather or one effect, the opacity, and whether lightning shows. They need a weather city.
- Effects pause behind maximised or full-screen windows, on battery (unless **Run on battery** is on), in Energy Saver, with Windows animations turned off, in remote desktop sessions, and while the screen is off or locked.
- **Troubleshooting** on the About page: a diagnostic log, with place names, wallpaper names and track titles masked unless **Include private details** is on.

### Changed
- The log carries the full date on each line, starts with the version, Windows build and monitors, and rolls over to `Overlook.log.1` at 1 MB.

### Testing the beta
- **Ctrl+Shift+D** in the settings window opens a hidden **Debug** page: simulate any weather, change the wind and the amount, preview the night look, keep effects running when they would pause, and **Copy report** for an issue. A **DEBUG MODE** label shows in the settings window and under each clock while it is on; Ctrl+Shift+D again turns it off.
- To hear about later betas, add `UpdateChannel=beta` under `[Clock]` in `Overlook.ini`.

## [0.3.1] - 2026-11-25

### Added
- **Update check** (`CheckForUpdates`, on by default; Settings › About). Once a day, Overlook asks GitHub whether a newer release is out. If one is, the tray menu shows **Update available**, a one-time notification says so, and the About page offers **Get the latest release**, which downloads `Overlook.zip` in your browser, and **What's new**. It never downloads or installs anything by itself. `UpdateChannel=beta` also counts pre-releases.

## [0.3.0] - 2026-11-23

### Added
- **Adapt to busy wallpapers** (`AdaptiveLegibility`, on by default; Settings › Look). On a busy wallpaper, such as bright sky through dark leaves, the clock strengthens its shadow and brings the weather and now-playing lines up to full opacity, as much as that wallpaper needs. If the text still clashes, it picks whichever of light or dark text reads better. Calm wallpapers look exactly as before.

## [0.2.1] - 2026-11-22

### Fixed
- Settings window, high contrast themes: the selected page and the selected item in a drop-down list are drawn in the theme's highlight colours, so their text is readable. Hovered pages get an outline, and the colour swatch's border follows the theme.

## [0.2.0] - 2026-11-22

### Added
- **Settings window**: tray menu › Settings…, or `Overlook.exe --settings`. Pages for Clock, Look, Weather, Now playing, Monitors and About, styled like Windows 11 Settings. It follows light, dark and high contrast, stays sharp at any display scaling, works from the keyboard and with screen readers.
- Each change is saved to `Overlook.ini` and applied at once. Comments and settings the window doesn't show are kept, and **Undo changes** puts the file back as it was when the window opened.
- **Settings for** edits one monitor's own settings, with **Reset** for each one. Under "All monitors", a setting a monitor keeps for itself says so, with **Use for all**.
- About page with the version, links to the source code, releases and issue forms, and the credits.
- Issue forms for bug reports and feature requests.

### Changed
- The exe's version information now matches the release.

## [0.1.0] - 2026-11-22

First public release.

### Added
- The date over a large time, centred on each monitor, in the style of the macOS lock screen. It sits on the desktop below the icons and every window.
- Light or dark text chosen from the wallpaper, tinted toward its colour. It fades along with Windows' own wallpaper crossfade.
- Smooth minute changes, run by the Windows compositor at the display's refresh rate.
- Weather line from Open-Meteo, no account or API key. Extras appear only when they matter: feels-like, wind, the hour rain is likely, UV, air quality, sunrise or sunset, and the moon's phase at night.
- Now playing from music apps, dimmed while paused.
- A clock on each monitor, with per-monitor settings.
- OLED care: slow pixel shift and night dimming.
- Pauses while the screen is off or locked; tray menu to hide the clocks or pick monitors; Start with Windows.

[Unreleased]: https://github.com/wallbangz/Overlook/compare/v0.6.0...HEAD
[0.6.0]: https://github.com/wallbangz/Overlook/compare/v0.5.1...v0.6.0
[0.6.0-beta.2]: https://github.com/wallbangz/Overlook/compare/v0.6.0-beta.1...v0.6.0-beta.2
[0.6.0-beta.1]: https://github.com/wallbangz/Overlook/compare/v0.5.1...v0.6.0-beta.1
[0.5.1]: https://github.com/wallbangz/Overlook/compare/v0.5.0...v0.5.1
[0.5.0]: https://github.com/wallbangz/Overlook/compare/v0.4.0...v0.5.0
[0.5.0-beta.3]: https://github.com/wallbangz/Overlook/compare/v0.5.0-beta.2...v0.5.0-beta.3
[0.5.0-beta.2]: https://github.com/wallbangz/Overlook/compare/v0.5.0-beta.1...v0.5.0-beta.2
[0.5.0-beta.1]: https://github.com/wallbangz/Overlook/compare/v0.4.0...v0.5.0-beta.1
[0.4.0]: https://github.com/wallbangz/Overlook/compare/v0.3.2...v0.4.0
[0.4.0-beta.5]: https://github.com/wallbangz/Overlook/compare/v0.4.0-beta.4...v0.4.0-beta.5
[0.4.0-beta.4]: https://github.com/wallbangz/Overlook/compare/v0.4.0-beta.3...v0.4.0-beta.4
[0.4.0-beta.3]: https://github.com/wallbangz/Overlook/compare/v0.4.0-beta.2...v0.4.0-beta.3
[0.4.0-beta.2]: https://github.com/wallbangz/Overlook/compare/v0.4.0-beta.1...v0.4.0-beta.2
[0.4.0-beta.1]: https://github.com/wallbangz/Overlook/compare/v0.3.1...v0.4.0-beta.1
[0.3.2]: https://github.com/wallbangz/Overlook/compare/v0.3.1...v0.3.2
[0.3.1]: https://github.com/wallbangz/Overlook/compare/v0.3.0...v0.3.1
[0.3.0]: https://github.com/wallbangz/Overlook/compare/v0.2.1...v0.3.0
[0.2.1]: https://github.com/wallbangz/Overlook/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/wallbangz/Overlook/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/wallbangz/Overlook/releases/tag/v0.1.0
