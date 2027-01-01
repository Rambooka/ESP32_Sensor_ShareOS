# Changelog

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
