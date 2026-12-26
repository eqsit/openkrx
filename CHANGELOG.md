# Changes

## v0.1.33

- Fixed extra shots and weapon changes when leaving TAS.
- Fixed Forward with a dummy and replay startup from the wrong position.
- Restored the autosave toggle and kept existing interval settings.
- Adjusted rewind history to available system memory.

## v0.1.32

- Fixed Quick Stop overriding safe directions chosen by Blatant. Braking stays active.

## v0.1.31

- KRX: updated Rocket Save, Avoid, Pilot, input prediction, aiming, TAS and HUD.

## v0.1.30

- Updated profiles, Avoid, TAS and controls.

## v0.1.23

- Release held actions when a key is released in a menu, chat or the console. Ignore keyboard repeat for toggle binds.
- Validate a single TAS track when the dummy is absent. Collect completed flow field benchmarks even with the overlay hidden.
- Keep replay metadata during JSON conversion, back up the original and skip existing files. Respect the playing state and selected path in the TAS editor.
- Fix Quick Stop at ledges, Pilot follow updates, Fent jump costs and Avoid handling of death tiles and teleports.
- Fix close hook targets, Hook Ride angles, dummy target filtering and the original aim for a direct Auto Unfreeze hit.

Also included from v0.1.22

- Default to Vulkan in the Linux and Windows x86-64 packages. Keep OpenGL available.
- Reduce map and tuning copies in synchronous Avoid, Pilot, AutoEdge, and weapon prediction. Keep candidate order.
- Validate both TAS tracks concurrently during Remove Useless and avoid waiting for a queued task to start.

## v0.1.22

- Default to Vulkan in the Linux and Windows x86-64 packages. Keep OpenGL available.
- Reduce map and tuning copies in synchronous Avoid, Pilot, AutoEdge, and weapon prediction. Keep candidate order.
- Validate both TAS tracks concurrently during Remove Useless and avoid waiting for a queued task to start.

## v0.1.20

- Enable client ads in chat by default. Keep the saved switch value and the automatic 1–5 minute interval.

## v0.1.19

- Rename the chat ad setting and add a configurable interval. The automatic interval still picks 1–5 minutes.

## v0.1.18

- Restore input-helper order and correct Hook target selection, automatic fire timing, and shotgun aiming.
- Use the actual Follow Player goal when deciding whether a teleporter can open in its flow field.
- Correct TAS freeze detection, rewind state, and recorded finish times.
- Use TAS-world positions in aim overlays and make Client ads opt-in by default.

## v0.1.17

- Добавлена вкладка Other с Telegram @openclients и переключателем рекламы.
- Добавлена периодическая отправка ссылки на GitHub Releases в личные сообщения. Сохранённое значение настройки учитывается.

## v0.1.16

- Исправлены Hook Aimbot, вероятность AutoShoot и задержки выстрела.
- Grenade Save учитывает отпускание Fire. Pilot обновляет поле при изменении препятствий, Blatant сохраняет порядок равных кандидатов.
- TAS ограничивает объём снимков. Prediction Benchmark можно остановить из меню. Flow Field Benchmark строит поле от финиша.

## v0.1.15

- Fent останавливается после текущего расчёта. Spectate Scan передаёт запись в TAS.
- Pilot сохраняет метки Finish. Исправлены сброс AutoEdge, отпускание AutoDrag, углы Aimbot и возврат оружия после Grenade Save.

## 0.1.10

- Reset stale Pilot plans on reconnect and lifecycle resets.
- Remove the custom Pilot time budget and evaluate the full configured population.
- Restore original labels for functions, settings and hotkeys.
- Add the missing Aimbot hotkey row. New Auto Edge bindings use hold behavior; existing toggle bindings remain recognized.

Linux builds and native/UI checks passed. Windows is cross-built with dependency checks; runtime execution was not tested.
