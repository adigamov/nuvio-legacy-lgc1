#ifndef NV_ANIMEREPARO_H
#define NV_ANIMEREPARO_H

#include "progresso.h"

// REPAIR OF KITSU-AS-SEASON ROWS IN THE NUVIO ACCOUNT (LG C1 fork, 29/11).
//
// animeep.h reads rows like "tt43691353 S50743E4" correctly on this TV, but
// the account keeps them as they are, so other Nuvio apps (PC, web) still
// cannot place those episodes. This module rewrites them in the account:
// for every row animeep translated with a CONFIRMED match (same show), it
// first writes the corrected row (same watch time; skipped when an identical
// corrected row is already there), and only after that succeeds deletes the
// bad one. A failure leaves the bad row for the next sync cycle; nothing is
// deleted without its replacement in place.

// From the progress pull (syncprog.c): a row whose server key was `chaveConta`
// and that animeep translated into `corrigido`.
void animereparo_anotar_progresso(int perfil, const char *chaveConta, const ProgRegistro *corrigido);

// From the sync cycle, after the account's watched rows were read: queues the
// repair of the active profile's bad rows (watched + progress) on a background
// thread. Cheap when there is nothing to fix.
void animereparo_rodar(void);

#endif
