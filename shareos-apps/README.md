# ShareOS apps for the room sensors

Two web apps for a [ShareOS](https://github.com/UniqueDroid/ShareOS) NAS that
belong to the firmware in this repository:

| App | What it does |
| --- | --- |
| [SensorBoard Firmware Store](apps/sensorboard-firmwarestore) | Keeps the firmware files on the NAS and sends them to the boards from the browser, after approval |
| [SensorBoard Logic](apps/sensorboard-logic) | Sets up the rules with which a board switches Tuya devices from its own values |

Each app is its folder: `app.json` (the manifest) and `files/` (the pages and
scripts). They load nothing from outside except the ShareOS SDK
(`/_shareos/app.js`, `/_shareos/theme.css`), which the NAS serves.

## Build and install

```powershell
python shareos-apps/tools/build.py
```

writes `shareos-apps/dist/<id>-<version>.sapp` for both apps (one app: add its
id; `--check` only checks the manifests). `dist/` is not in git. Install a
package on the NAS under APPS > Store > Install package.

These apps are not in the ShareOS app store, so the NAS does not offer them or
their updates by itself.

## Where the files come from

- `tools/build.py` is a copy from
  [UniqueDroid/ShareOS-Apps](https://github.com/UniqueDroid/ShareOS-Apps) and
  is under the GNU General Public License, version 2 (`COPYING`).
- The line ends of all files here stay as they are (`.gitattributes`): a
  package is built from the files byte for byte, so the same source gives the
  same package on every PC.
