#ifndef FACTORY_RESET_H
#define FACTORY_RESET_H

// Count quick power cycles and clear Zigbee pairing when the threshold is reached.
// Call once at application start. A normal boot clears the count.
void factory_reset_boot_check(void);

// Broadcast a Zigbee leave and reset after NETWORK_DOWN, with a timeout as fallback.
void factory_reset_leave_network_and_reset(void);

// Call from the stack-status callback when the network goes down: completes a
// pending leave-and-reset promptly.
void factory_reset_network_down(void);

#endif  // FACTORY_RESET_H
