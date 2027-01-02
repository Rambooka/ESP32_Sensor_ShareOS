# Changelog

## 1.1.0

- **Timeline**: a new tab draws the values of a sensor over the last 24 hours
  or 7 days, with the limits of its rules and, per rule, the times it was
  active, held by hand, or did not reach its device.
- **Hold**: keeps the devices of a rule on or off for 15 minutes to 24 hours,
  whatever the value is; afterwards the rule decides again. A hold can be
  ended early. Needs firmware v1.6.0.
- **Days of the week**: a rule can run on some days only. Needs firmware
  v1.6.0.
- **Sunrise and sunset**: the hours of a rule can begin or end at sunrise or
  sunset, with minutes before or after. The board works the times out from
  the place of the house, set in the settings. Needs firmware v1.6.0.
- **Second device**: a rule can switch two devices, each with its own action
  at the start and at the end.
- The app says so before sending when a board's firmware is too old for a
  rule.

## 1.0.1

- A window that ShareOS opened without access to the folders of the box says
  why and what helps: the sign-in to ShareOS has run out, sign in again and
  open the app from there. Before, it only said that the app is opened from
  ShareOS, which it was.
- Once a window's access has run out (after 8 hours), the message says so
  instead of "no access".

## 1.0.0

- First version: rules per sensor (value above or below a limit, the value it
  ends at, how long it must last, hours of the day, shortest on and off
  times), one Tuya device per rule taken from the TuyaPulse app's list or
  added by hand, sending to the board signed and encrypted with the approval
  password, state of every rule as the board reports it, trying a rule, dry
  run, pause, and a log of what the boards did.
