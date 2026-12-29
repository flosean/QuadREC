#include "remote_session.h"
#include <string.h>

bool remote_same_peer(remote_peer_t a, remote_peer_t b)
{
    return a.protocol == b.protocol && a.type == b.type && !memcmp(a.address, b.address, 6);
}

bool remote_same_link(remote_link_t a, remote_link_t b)
{
    return a.generation != 0 && a.generation == b.generation && remote_same_peer(a.peer, b.peer);
}

bool remote_take_ticket(remote_link_t active, remote_ticket_t ticket, uint32_t *last, uint32_t now)
{
    if (!remote_same_link(active, ticket.link) || !ticket.id || (int32_t)(ticket.id - *last) <= 0 ||
        now - ticket.created_ms >= 1000) return false;
    *last = ticket.id;
    return true;
}

static bool matches(const remote_session_t *s, remote_link_t link)
{
    return s->connected && remote_same_link(s->link, link);
}

bool remote_begin(remote_session_t *s, remote_peer_t peer)
{
    if (s->connected || (s->uncertain && !remote_same_peer(s->link.peer, peer)) ||
        peer.protocol == CAMERA_PROTOCOL_NONE || peer.type > 1 ||
        !memcmp(peer.address, (uint8_t[6]){0}, 6)) return false;
    uint32_t generation = s->link.generation + 1;
    *s = (remote_session_t){
        .link = {peer, generation ? generation : 1},
        .state = {.protocol = peer.protocol, .phase = CAMERA_PHASE_VERIFYING},
        .connected = true, .uncertain = s->uncertain,
    };
    return true;
}

static bool known(const camera_controller_state_t *c)
{
    return c->link_connected && c->phase == CAMERA_PHASE_READY &&
           (c->recording_valid || ((c->protocol == CAMERA_PROTOCOL_GOPRO ||
                                    c->protocol == CAMERA_PROTOCOL_DJI_NANO ||
                                    c->protocol == CAMERA_PROTOCOL_DJI_RSDK) &&
                                   c->snapshot.valid && c->snapshot.mode_valid && c->snapshot.photo_mode &&
                                   !c->snapshot.video_mode && !c->recording && !c->snapshot.starting));
}

bool remote_status_known(const remote_session_t *s, uint32_t now)
{
    return s->connected && s->reported && !s->draining && known(&s->state) && now - s->report_ms < 5000;
}

static bool transitioning(const camera_controller_state_t *c)
{
    return c->snapshot.starting || c->saving || c->command_pending;
}

bool remote_stalled(const remote_session_t *s, uint32_t now)
{
    return s->connected && s->reported && transitioning(&s->state) &&
           now - s->transition_ms >= 12000;
}

bool remote_report(remote_session_t *s, remote_link_t link, const camera_controller_state_t *status, remote_stamp_t stamp)
{
    uint32_t sample_ms = stamp.ms;
    if (!matches(s, link) || status->protocol != link.peer.protocol ||
        (s->reported && ((int32_t)(sample_ms - s->report_ms) < 0 ||
                         (int32_t)(stamp.sequence - s->report_sequence) <= 0))) return false;
    if (transitioning(status) && !transitioning(&s->state)) s->transition_ms = sample_ms;
    bool already_stopped = s->state.record_result == CAMERA_RECORD_UNEXPECTED_STOP;
    s->reported = true;
    s->report_sequence = stamp.sequence;
    s->report_ms = sample_ms;
    s->state = *status;
    if (s->draining) {
        /* Keep listening until the transport actually closes. A local
         * camera shutter can race the user's decision to switch. */
        s->uncertain |= !known(status) || status->recording || status->saving ||
                        status->snapshot.starting || status->command_pending;
        return true;
    }
    if (known(status)) s->uncertain = false;
    if (!s->queued && (!s->feedback.pending || (int32_t)(sample_ms - s->feedback.requested_ms) > 0))
        recording_feedback_apply(&s->feedback, sample_ms, &s->state);
    if (!already_stopped && s->state.record_result == CAMERA_RECORD_UNEXPECTED_STOP)
        s->stopped_ms = sample_ms;
    return true;
}

bool remote_confirmed(const remote_session_t *s, uint32_t now)
{
    return remote_status_known(s, now) && s->state.recording_valid &&
           s->state.recording && !s->state.saving && !s->state.snapshot.starting;
}

bool remote_can_shutter(const remote_session_t *s, uint32_t now)
{
    return remote_status_known(s, now) && !s->uncertain && !s->queued && !s->feedback.pending &&
           !s->state.snapshot.starting && camera_can_request_recording(&s->state);
}

bool remote_shutter(remote_session_t *s, uint32_t now, remote_ticket_t *out)
{
    if (!remote_can_shutter(s, now)) return false;
    if (!++s->request) ++s->request;
    s->queued = true;
    s->queued_ms = now;
    s->requested_start = !s->state.recording;
    *out = (remote_ticket_t){s->link, s->request, s->requested_start, now};
    return true;
}

bool remote_sent(remote_session_t *s, remote_ticket_t ticket, bool accepted, uint32_t now)
{
    if (!s->queued || !matches(s, ticket.link) || ticket.id != s->request ||
        ticket.start != s->requested_start || ticket.created_ms != s->queued_ms) return false;
    s->queued = false;
    recording_feedback_request(&s->feedback, now, ticket.start, accepted);
    s->state.record_result = s->feedback.result;
    return true;
}

static bool in_progress(const remote_session_t *s)
{
    return s->queued || s->feedback.pending || s->state.command_pending ||
           s->state.snapshot.starting || s->state.recording || s->state.saving;
}

bool remote_drain(remote_session_t *s, uint32_t now)
{
    if (!remote_status_known(s, now) || in_progress(s) || s->uncertain) return false;
    s->draining = true;
    return true;
}

bool remote_closed(remote_session_t *s, remote_link_t link)
{
    if (!matches(s, link)) return false;
    bool uncertain = s->uncertain || in_progress(s) || s->state.record_result == CAMERA_RECORD_UNKNOWN;
    *s = (remote_session_t){.link = link, .uncertain = uncertain};
    return true;
}

void remote_leave_unconfirmed(remote_session_t *s)
{
    if (!s->connected) s->uncertain = false;
}
