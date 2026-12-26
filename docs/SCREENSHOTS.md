# Screenshots

Every image on this page is rendered by the firmware's **own UI code** in the host simulator
(`sim/reference/*.png`, diffed in CI by `npm run sim:check`), so it is the real layout — not a
mockup. The default theme is **slate**. See the [README](../README.md) for the project overview and
[`MCP-API.md`](MCP-API.md) for the row types and tools behind each screen.

| Ask | Alert |
|---|---|
| ![Ask modal: "Claude asks: Deploy to production?" with Yes, No and Cancel](../sim/reference/modal.png) | ![An alert banner reading "Deploy failed / Check the build logs" over a Deploy button](../sim/reference/alert.png) |
| A question and options block until you tap — the answer returns in the same tool call; a question nobody answers clears itself after about 10 s. | A banner over the current screen, with an unresolved-alert count in the status strip. |

| Paper | Contrast |
|---|---|
| ![The paper (light) theme showing the same ask modal on a white background](../sim/reference/theme-paper.png) | ![The contrast theme: large type on black, with a WiFi-offline banner and bigger touch targets](../sim/reference/theme-contrast.png) |
| A light theme for bright rooms. | Black background, larger type and bigger touch targets. |

| Dashboard | Thermostat |
|---|---|
| ![A dashboard with a status row, a climate row, a three-cell car status row, four scene buttons and a message card](../sim/reference/dashboard.png) | ![Thermostat sheet with Now 21.5 °C, a 22 °C target, −/+ and Cancel/Apply](../sim/reference/climate-modal.png) |
| A typical dashboard screen: status, climate, multi-status, scene bar and message rows on one screen; the message wraps to two lines, ellipsizes and opens on tap. | Tap a climate row to set the target; Apply calls `climate.set_temperature`. |

| Messages | Message detail |
|---|---|
| ![Two message rows in the contrast theme: marvin's truncated build note and Claude's short note, each with a tap arrow](../sim/reference/message.png) | ![Message detail sheet: marvin, a UTC timestamp, the full text and an X close button](../sim/reference/message-modal.png) |
| A message row is a one-glance preview from the agent; the text ellipsizes after two lines. | Tap the row for the full text and the device-stamped UTC timestamp; close with the X or a tap outside. |

| Clock | Timer |
|---|---|
| ![Two clock rows: Local with the date line Sat 26 Dec and 09:05, and Time with 09:05; the footer shows 26-Dec-26 09:05 am next to Desk](../sim/reference/clock.png) | ![Two timer rows: Tea running at 3:15 in accent colour and Eggs idle at 3:00; the footer shows 26-Dec-26 09:05 am](../sim/reference/timer.png) |
| A `clock` row shows local HH:MM (and an optional date line) from the device clock and the policy's UTC offset; the footer carries the same date-time. | A `timer` row counts down by itself; tap it for Start / Pause / Reset, and a "Timer done" alert plus a `timer_done` event fire at zero. |

| Timer sheet | Footer under load |
|---|---|
| ![Timer sheet for Tea: Paused, 3:15, Start / Pause / Reset and Close](../sim/reference/timer-modal.png) | ![Long screen title with an offline indicator, alert badge and footer date-time 26-Dec-26 01:51 pm](../sim/reference/footer-stress.png) |
| The tap-opened sheet: Start, Pause, Reset, Close. | Worst-case footer: long title, offline, alert badge and the date-time (`dd-mmm-yy hh:mm am/pm`); the title ellipsizes first. |

| Entity rows | Entity sheet |
|---|---|
| ![A screen of generic Home Assistant entity rows: a light, a switch, a media player, a select, a number and a scene](../sim/reference/entity.png) | ![A light entity sheet with On, Off and Cancel](../sim/reference/entity-light-modal.png) |
| Any whitelisted Home Assistant domain as a row; the poller keeps the state and tone live. | One tap opens the domain's fixed controls; each button queues an HA call off the render task. |

| Device status | Scenes |
|---|---|
| ![Device status sheet listing SSID, Network (`cyd4agents` and IP), firmware, uptime, heap, HA URL, rev and prompt](../sim/reference/status-modal.png) | ![Two scene bars with Work, Focus, Relax, Night and All on/off](../sim/reference/scene-bar.png) |
| Tap the WiFi/HA cluster; no token is ever shown. | Up to four equal scene buttons, each a single tap. |

| Classic rows | Messages on a dashboard (contrast) |
|---|---|
| ![The five classic row types: status, toggle, stepper, action and divider](../sim/reference/default.png) | ![A dense eight-row screen in the contrast theme](../sim/reference/dense.png) |
| The original five: `status`, `toggle`, `stepper`, `action`, `divider`. | Six to eight rows scroll inside the row container while keeping 36 px touch targets. |
