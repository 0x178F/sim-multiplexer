#pragma once
/* The watchdog reload is where the firmware's busy-wait loops give the world a
   turn -- at() spins on millis() and calls it every pass. On the board the
   clock runs on its own; here it does not, so reload() is what advances the
   virtual clock and lets the modem answer. Nothing about the firmware changes:
   it is already calling this exactly where it has to. */
class IWatchdogClass {
 public:
  void begin(unsigned long) {}
  void reload();
};
extern IWatchdogClass IWatchdog;
