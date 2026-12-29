#pragma once
#include "recording_feedback.h"

typedef struct {
    camera_protocol_t protocol;
    uint8_t address[6], type;
} remote_peer_t;

typedef struct {
    remote_peer_t peer;
    uint32_t generation;
} remote_link_t;

typedef struct {
    remote_link_t link;
    uint32_t id;
    bool start;
    uint32_t created_ms;
} remote_ticket_t;

/* The transport increments sequence for each actual notification, even when
 * two frames are decoded in a single millisecond. Both fields may wrap. */
typedef struct { uint32_t ms, sequence; } remote_stamp_t;

/* The controller task owns this state. The transport carries a copy of
 * the link or ticket it received, never a pointer to the current one. */
typedef struct {
    remote_link_t link;
    camera_controller_state_t state;
    recording_feedback_t feedback;
    uint32_t report_ms, report_sequence, request, queued_ms;
    uint32_t transition_ms, stopped_ms;
    bool connected, queued, requested_start, draining, uncertain, reported;
} remote_session_t;

bool remote_same_peer(remote_peer_t a, remote_peer_t b);
bool remote_same_link(remote_link_t a, remote_link_t b);
/* Transport-side check, before a write. The counter belongs to one link. */
bool remote_take_ticket(remote_link_t active, remote_ticket_t ticket, uint32_t *last, uint32_t now);
bool remote_begin(remote_session_t *s, remote_peer_t peer);
/* Use the time of the camera sample. Polling a snapshot cannot renew it. */
bool remote_report(remote_session_t *s, remote_link_t link, const camera_controller_state_t *status, remote_stamp_t stamp);
bool remote_status_known(const remote_session_t *s, uint32_t now);
bool remote_stalled(const remote_session_t *s, uint32_t now);
bool remote_can_shutter(const remote_session_t *s, uint32_t now);
bool remote_shutter(remote_session_t *s, uint32_t now, remote_ticket_t *out);
bool remote_sent(remote_session_t *s, remote_ticket_t ticket, bool accepted, uint32_t now);
bool remote_confirmed(const remote_session_t *s, uint32_t now);
bool remote_drain(remote_session_t *s, uint32_t now);
/* Closed means the physical link, workers and callbacks have all drained. */
bool remote_closed(remote_session_t *s, remote_link_t link);
void remote_leave_unconfirmed(remote_session_t *s);
