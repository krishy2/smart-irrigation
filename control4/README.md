# Control4 driver: MQTT Irrigation (`cp_mqtt_irrigation.c4z`)

Standalone home of the Control4 driver for the Smart Irrigation devices (and,
as a second mode, for plain Tasmota relay boards). User documentation:
[drivers/cp_mqtt_irrigation/www/documentation/index.md](drivers/cp_mqtt_irrigation/www/documentation/index.md).

## Required package

The driver talks MQTT through the **MQTT Broker** driver, `cp_mqtt_broker.c4z`,
from [krishy2/control4-mqtt](https://github.com/krishy2/control4-mqtt/releases/latest).
Install that one driver from the package; nothing else from it is needed.

## Build and test

Needs `luajit` and `python3`.

```sh
make test     # Lua tests under the Control4 shim
make build    # tests, then dist/cp_mqtt_irrigation.c4z, then a smoke load of the bundle
```

`tools/bundle.py` puts every required module into `driver.lua` as
`package.preload` entries, so the .c4z has no dependencies besides the
controller.

## Layout (and moving it into control4-mqtt)

The layout is the same as control4-mqtt, so when testing is done the driver
moves back as is:

| Here | In control4-mqtt |
|---|---|
| `drivers/cp_mqtt_irrigation/` | same path |
| `src/mqtt/irrigation.lua`, `src/mqtt/irrigation_device.lua` | same path |
| `test/test_mqtt_irrigation*.lua` | same path |
| `src/lib/`, `src/mqtt/autobind.lua`, `src/constants.lua`, `vendor/`, `test/{testlib,c4_shim,c4_fixtures}.lua` | copies of control4-mqtt's own files: do **not** move them back |

When moving back, also add `["cp_mqtt_irrigation.c4z"] = 5002` to
`AutoBind.CONSUMERS` in `src/mqtt/autobind.lua`, the file to `DRIVER_FILENAMES`
in the broker's `driver.lua`, and the driver to the README / broker docs
tables and the release notes in `.github/workflows/release-request.yml`.

## License

The files under `src/lib/`, `src/mqtt/autobind.lua`, `src/constants.lua` and
`test/` are copied from control4-mqtt (AGPL-3.0, derived from Finite Labs'
control4-mqtt), and `vendor/` holds third-party libraries under their own
licenses. The driver in this folder is distributed under AGPL-3.0 accordingly.
