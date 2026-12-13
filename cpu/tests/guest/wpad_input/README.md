# WPAD vIOS probe

This fixture opens `/dev/wpad` in the host VM, issues the internal
`WII_WPAD_IOCTL_READ` request for slot 0, and writes the returned report to
`0x80001000`.

The transport is a VM probe, not the retail IOS WPAD ABI and not a Bluetooth
HCI implementation. It exists to test the host input model and the IOS mailbox
path independently of libogc's BTE stack.

## Results

| Word | Meaning |
|---|---|
| `80001000` | `/dev/wpad` descriptor, or a negative error |
| `80001004` | ioctl result |
| `80001008` | held button mask |
| `8000100C` | button-down mask |
| `80001010` | accelerometer X |
| `80001014` | accelerometer Y |
| `80001018` | accelerometer Z |
| `8000101C` | connected flag |
| `80001020` | report sequence |

Set `WII_WPAD_BUTTONS=<hex>` in `run_guest` to inject a held mask, and
optionally `WII_WPAD_SLOT` / `WII_WPAD_ACCEL=x,y,z`.
