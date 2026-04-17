# CAT2 Payment Simulation

This folder contains two ESP32 Wokwi/PlatformIO projects:

- `server`: payment account validation and debit processor.
- `client`: keypad/LCD payment terminal.

## Test Accounts

| Method | ID | Balance |
| --- | --- | --- |
| Debit | 1234 | Rs. 5000 |
| Credit | 9876 | Rs. 10000 |
| UPI | 9999 | Rs. 2500 |

## Run

Open both projects separately in Wokwi or build them with PlatformIO:

```sh
cd CAT2/server
pio run
```

```sh
cd CAT2/client
pio run
```

Start the server simulation first, then the client simulation. In the client:

1. Choose `1`, `2`, or `3`, then press `#`.
2. Enter the matching numeric ID, then press `#`.
3. Enter the amount, then press `#`.
4. Press `#` again to return to the menu after the result.

`*` works as backspace while entering values.

## UPI Terminal Approval

For UPI payments, keep one terminal open to watch approval requests:

```sh
mosquitto_sub -h broker.hivemq.com -t "Dharanesh/payment/upi/confirmRequest" -v
```

When a request appears, approve it from another terminal:

```sh
mosquitto_pub -h broker.hivemq.com -t "Dharanesh/payment/upi/confirmResponse" -m "y"
```

Reject it with:

```sh
mosquitto_pub -h broker.hivemq.com -t "Dharanesh/payment/upi/confirmResponse" -m "n"
```

The client LCD will show `UPI Approval...` until the terminal response arrives.
