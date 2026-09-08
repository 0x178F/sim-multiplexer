#pragma once
/* IPv4 parsing for the stored network config.
 *
 * IPAddress::fromString writes octets as it parses and reports failure through
 * a return value the loader dropped, so a config with one bad octet left the
 * address half overwritten: the good prefix from the file, the rest from
 * whatever the variable held before. The board then came up on an address
 * nobody configured, which on a static-IP deployment means it does not come up
 * at all.
 *
 * All or nothing: out is only touched when the whole string parses.
 */

#include <stdbool.h>
#include <stdint.h>

bool parseIpv4(const char* s, uint8_t out[4]);

/* Can this triple actually be used as a static configuration on this link?
 *
 * Syntax is not enough. "255.255.255.255" and "0.0.0.0" are dotted quads and
 * both are accepted by IPAddress::fromString, and the board reboots into
 * whatever it was given: the broadcast address takes it off the network with
 * OTA and the REST API gone together, recoverable only by reflashing over
 * serial, and the all-zero address quietly turns on DHCP while the reply still
 * reports the address that was asked for.
 *
 * The rules: neither the host address nor the gateway may be all-zero, all-ones
 * or the subnet's own network or broadcast address, the mask must be a run of
 * ones followed by a run of zeroes, and the gateway has to be on the same
 * subnet as the host -- otherwise there is nothing to route through. */
bool netConfigUsable(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);
