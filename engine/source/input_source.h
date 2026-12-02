/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Controlled source lifetime and ownership inspection. Keep these declarations
 * independent of SDL so recording sessions can coordinate the existing input
 * backend without depending on its device representation.
 */
#ifndef OPENBOR_INPUT_SOURCE_H
#define OPENBOR_INPUT_SOURCE_H

#include "input_recording.h"
#include "input_execution.h"

struct s_playercontrols;

/* The engine thread may inspect this snapshot between operations or from an
 * input callback. It does not reserve the backend or extend a recording's
 * lifetime. Pointer values identify current borrowers; they do not grant
 * access to a session's private recording or permission to create another
 * replay cursor. Do not retain or dereference those identities beyond this
 * snapshot's lifetime. Callers must not replace or free an owner while either
 * identity still matches it.
 *
 * idle is false while dispatch/application, an assigned tick, or a repeated
 * execution scope is in flight.
 * Playback remains selected at EOF/error until an explicit stop or teardown.
 * source_failed can remain true after stop released the playback borrower,
 * so an unselected source alone does not establish successful live recovery.
 */
typedef struct s_input_source_status
{
    const s_input_recording *recording;
    const s_input_recording *playback;
    uint64_t playback_generation;
    size_t playback_index;
    e_input_replay_state playback_state;
    int playback_selected;
    int playback_context_current;
    int source_failed;
    int idle;
} s_input_source_status;

/* Copy only retained state. This does not prepare/capture input, validate or
 * advance a replay cursor, execute hooks, or change host modes. NULL is a
 * no-op. The snapshot is current only until the next backend operation. */
void control_get_input_source_status(s_input_source_status *status);

/* Damon V. Caskey - 2026-12-01
 * Owned C-only checkpoint of player input and the backend's logical applied
 * and preview projections. The opaque owner keeps independent player queues;
 * initialize its pointer to NULL and release it with the matching function.
 * Capture replaces a prior checkpoint only after every player copy succeeds.
 */
typedef struct s_input_applied_checkpoint s_input_applied_checkpoint;
typedef struct s_input_applied_checkpoint_restore s_input_applied_checkpoint_restore;

/* Capture/restore require an idle controlled live tick context, no recording
 * observer/playback attachment or source/collection failure, and the complete
 * registered player/control layout. Restore additionally requires the same
 * context and registration/callback/control-object lifetime. Reusing an old
 * address after unregister or rebind does not restore that lifetime.
 *
 * Operations are transactional across all players. Failed capture preserves
 * the caller's old checkpoint; failed restore preserves every live value and
 * allocation. Successful restore reuses adequate player queue allocations and
 * invalidates source freshness rather than manufacturing a recording start.
 *
 * Device collection, pending/future timeline packets, the timeline baseline
 * and forward identities, source cursors/owners, callbacks, SDL effects, engine
 * native command history, and world state are excluded. Restoring this layer
 * alone does not rewind gameplay or select a source. The caller supplies the
 * matching world and subsequent assigned input through its own replay work.
 */
int control_input_checkpoint_capture(s_input_applied_checkpoint **checkpoint,
    struct s_playercontrols **playercontrols, int numplayers);
int control_input_checkpoint_restore(const s_input_applied_checkpoint *checkpoint,
    struct s_playercontrols **playercontrols, int numplayers);
void control_input_checkpoint_free(s_input_applied_checkpoint **checkpoint);

/* Damon V. Caskey - 2026-12-02
 * Short-lived restore plans let an engine coordinator prepare every component
 * before publishing any of them. Initialize the plan owner to NULL. Prepare
 * stages queue growth without changing live input and replaces an old plan
 * only on success. The controls array is copied; the checkpoint and registered
 * player/control objects must stay alive and the checkpoint must not change.
 *
 * Validate again after all component preparation. Between preparation, final
 * validation and all commits, the engine thread must remain idle: no callbacks,
 * input operations or owner/lifecycle changes are permitted. Commit requires
 * a successfully validated plan, performs no allocations or callbacks, cannot
 * fail, and consumes the plan. Discard consumes only prepared storage and is
 * safe after input teardown. These operations do not provide synchronization.
 * Legacy restore uses the same staging internally, retaining its allocation-
 * free path when existing player queue capacity is sufficient.
 */
int control_input_checkpoint_prepare(const s_input_applied_checkpoint *checkpoint,
    struct s_playercontrols **playercontrols, int numplayers,
    s_input_applied_checkpoint_restore **owner);
int control_input_checkpoint_validate(const s_input_applied_checkpoint_restore *plan);
void control_input_checkpoint_commit(s_input_applied_checkpoint_restore **owner);
void control_input_checkpoint_discard(s_input_applied_checkpoint_restore **owner);

/* These C-only entry points support a controlled fresh-context recording.
 * Reset deliberately polls once for a held baseline, discards earlier source
 * history and resets input delivery state. The caller separately restores its
 * game world; this is not a world save/restore API. The fixed relative-mode
 * capability is part of the start contract. Attach is passive and requires
 * this fresh boundary before the first capture/admission. Playback restores
 * recorded input configuration/baseline, never local physical state.
 * Caller-owned recordings must outlive an attachment or playback cursor.
 * The controls array itself is borrowed only for the duration of each call;
 * its registered control objects remain caller-owned and must stay alive
 * while registered with the backend.
 */
int control_reset_live_input_context(struct s_playercontrols **playercontrols,
    int numplayers, uint64_t world_time, int relative_mouse_supported);
int control_start_input_recording(s_input_recording *recording,
    struct s_playercontrols **playercontrols, int numplayers);
int control_stop_input_recording(void);
int control_start_input_playback(const s_input_recording *recording,
    struct s_playercontrols **playercontrols, int numplayers, uint64_t world_time);
int control_stop_input_playback(void);

#endif
