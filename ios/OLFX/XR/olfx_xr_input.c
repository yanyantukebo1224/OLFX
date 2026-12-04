// OLFX OpenXR: actions and input.
//
// There are no Touch controllers on a phone, so they are stood in for by what exists:
//  - hands (Apple Vision): grip/aim pose = the palm; trigger = thumb-index pinch; squeeze = closed fist;
//  - a game controller (GCController, via olfx_xr_publish_pad): thumbsticks, triggers, grips, A/B/X/Y, menu.
// Any suggested binding is accepted whatever its interaction profile; paths like
// /user/hand/left/input/trigger/value are evaluated on demand from the latest data.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "olfx_xr_internal.h"

typedef struct { char name[64]; } aset_t;
typedef struct {
	char name[64]; XrActionType type; aset_t *set; int nsub; XrPath sub[4];
	char binds[32][96]; int nbind;
	float sync_value[3][2]; XrBool32 sync_active[3], sync_changed[3]; XrTime sync_last_change[3];
} action_t;
static action_t *g_actions[256];
static int g_action_count;
static aset_t *g_attached_sets[32];
static int g_attached_count;
static int eval_action(const action_t *a, XrPath sub, float *x, float *y);

void olfx_xr_input_session_reset(void)
{
	g_attached_count = 0;
	for (int i = 0; i < g_action_count; ++i) {
		memset(g_actions[i]->sync_value, 0, sizeof g_actions[i]->sync_value);
		memset(g_actions[i]->sync_active, 0, sizeof g_actions[i]->sync_active);
		memset(g_actions[i]->sync_changed, 0, sizeof g_actions[i]->sync_changed);
		memset(g_actions[i]->sync_last_change, 0, sizeof g_actions[i]->sync_last_change);
	}
}

OLFX_FN(xrCreateActionSet)(XrInstance i, const XrActionSetCreateInfo *ci, XrActionSet *out)
{
	(void)i; if (!ci || !out || ci->type != XR_TYPE_ACTION_SET_CREATE_INFO) return XR_ERROR_VALIDATION_FAILURE;
	aset_t *s = calloc(1, sizeof *s); if (!s) return XR_ERROR_OUT_OF_MEMORY;
	snprintf(s->name, sizeof s->name, "%s", ci->actionSetName); *out = (XrActionSet)s; return XR_SUCCESS;
}
OLFX_FN(xrDestroyActionSet)(XrActionSet set)
{
	if (!set) return XR_ERROR_HANDLE_INVALID;
	aset_t *s = (aset_t *)set;
	for (int i = 0; i < g_action_count; ++i) if (g_actions[i]->set == s) return XR_ERROR_CALL_ORDER_INVALID;
	for (int i = 0; i < g_attached_count; ++i) if (g_attached_sets[i] == s) {
		memmove(&g_attached_sets[i], &g_attached_sets[i + 1], (g_attached_count - i - 1) * sizeof(g_attached_sets[0])); --g_attached_count; break;
	}
	free(s); return XR_SUCCESS;
}
OLFX_FN(xrCreateAction)(XrActionSet set, const XrActionCreateInfo *ci, XrAction *out)
{
	if (!set || !ci || !out || ci->type != XR_TYPE_ACTION_CREATE_INFO || g_action_count >= 256) return XR_ERROR_VALIDATION_FAILURE;
	action_t *a = calloc(1, sizeof *a); if (!a) return XR_ERROR_OUT_OF_MEMORY;
	if (ci->countSubactionPaths > 4 || (ci->countSubactionPaths && !ci->subactionPaths)) { free(a); return XR_ERROR_VALIDATION_FAILURE; }
	a->set = (aset_t *)set; snprintf(a->name, sizeof a->name, "%s", ci->actionName); a->type = ci->actionType;
	a->nsub = (int)ci->countSubactionPaths;
	for (int k = 0; k < a->nsub; k++) a->sub[k] = ci->subactionPaths[k];
	g_actions[g_action_count++] = a; *out = (XrAction)a; return XR_SUCCESS;
}
OLFX_FN(xrDestroyAction)(XrAction action)
{
	if (!action) return XR_ERROR_HANDLE_INVALID;
	action_t *a = (action_t *)action; int found = 0;
	for (int i = 0; i < g_action_count; ++i) if (g_actions[i] == a) {
		memmove(&g_actions[i], &g_actions[i + 1], (g_action_count - i - 1) * sizeof(g_actions[0])); --g_action_count; found = 1; break;
	}
	if (!found) return XR_ERROR_HANDLE_INVALID;
	free(a); return XR_SUCCESS;
}
OLFX_FN(xrSuggestInteractionProfileBindings)(XrInstance i, const XrInteractionProfileSuggestedBinding *sb)
{
	(void)i; OLFX_LOG("suggest bindings for %s (%u)", olfx_path_str(sb->interactionProfile), sb->countSuggestedBindings);
	for (uint32_t k = 0; k < sb->countSuggestedBindings; k++) {
		action_t *a = (action_t *)sb->suggestedBindings[k].action; const char *p = olfx_path_str(sb->suggestedBindings[k].binding);
		int dup = 0; for (int b = 0; b < a->nbind; b++) if (!strcmp(a->binds[b], p)) dup = 1;
		if (!dup && a->nbind < 32) snprintf(a->binds[a->nbind++], sizeof a->binds[0], "%s", p);
	}
	return XR_SUCCESS;
}
OLFX_FN(xrAttachSessionActionSets)(XrSession s, const XrSessionActionSetsAttachInfo *ai)
{
	if (s != (XrSession)&g_sess || !ai || ai->type != XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO ||
	    (ai->countActionSets && !ai->actionSets) || ai->countActionSets > 32) return XR_ERROR_VALIDATION_FAILURE;
	if (g_attached_count) return XR_ERROR_ACTIONSETS_ALREADY_ATTACHED;
	for (uint32_t i = 0; i < ai->countActionSets; ++i) g_attached_sets[g_attached_count++] = (aset_t *)ai->actionSets[i];
	olfx_push_event(XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED, 0); return XR_SUCCESS;
}
OLFX_FN(xrGetCurrentInteractionProfile)(XrSession s, XrPath top, XrInteractionProfileState *st)
{
	if (s != (XrSession)&g_sess || !g_sess.alive) return XR_ERROR_HANDLE_INVALID;
	if (!st || st->type != XR_TYPE_INTERACTION_PROFILE_STATE) return XR_ERROR_VALIDATION_FAILURE;
	const char *user = olfx_path_str(top);
	int hand = !strcmp(user, "/user/hand/left") ? 0 : !strcmp(user, "/user/hand/right") ? 1 : -1;
	if (hand < 0) return XR_ERROR_PATH_UNSUPPORTED;
	olfx_hand h; olfx_get_hand(hand, &h);
	olfx_pad pad; olfx_get_pad(&pad);
	const char *profile = "/interaction_profiles/oculus/touch_controller";
	if (olfx_xr_extension_enabled("XR_EXT_hand_interaction") &&
	    (h.active || pad.v[26 + hand] > 0.5f))
		profile = "/interaction_profiles/ext/hand_interaction_ext";
	else if (pad.v[24 + hand] <= 0.5f && pad.v[26 + hand] <= 0.5f)
		profile = NULL;
	st->interactionProfile = XR_NULL_PATH;
	return profile ? olfx_string_to_path(profile, &st->interactionProfile) : XR_SUCCESS;
}
OLFX_FN(xrSyncActions)(XrSession s, const XrActionsSyncInfo *si)
{
	if (s != (XrSession)&g_sess || !si || si->type != XR_TYPE_ACTIONS_SYNC_INFO ||
	    (si->countActiveActionSets && !si->activeActionSets)) return XR_ERROR_VALIDATION_FAILURE;
	for (uint32_t i = 0; i < si->countActiveActionSets; ++i) {
		int attached = 0; for (int j = 0; j < g_attached_count; ++j) if (g_attached_sets[j] == (aset_t *)si->activeActionSets[i].actionSet) attached = 1;
		if (!attached) return XR_ERROR_ACTIONSET_NOT_ATTACHED;
	}
	XrTime now = olfx_now();
	for (int i = 0; i < g_action_count; ++i) {
		action_t *a = g_actions[i]; int enabled = 0;
		for (uint32_t j = 0; j < si->countActiveActionSets; ++j) if (a->set == (aset_t *)si->activeActionSets[j].actionSet) enabled = 1;
		for (int side = 0; side < 3; ++side) {
			float x = 0, y = 0; XrPath sub = 0;
			if (side == 1) olfx_string_to_path("/user/hand/left", &sub);
			if (side == 2) olfx_string_to_path("/user/hand/right", &sub);
			int active = enabled ? eval_action(a, sub, &x, &y) : 0;
			int changed = active != (int)a->sync_active[side] || fabsf(x - a->sync_value[side][0]) > 0.0001f || fabsf(y - a->sync_value[side][1]) > 0.0001f;
			a->sync_changed[side] = active ? (changed ? XR_TRUE : XR_FALSE) : XR_FALSE;
			if (changed) a->sync_last_change[side] = now;
			a->sync_active[side] = active ? XR_TRUE : XR_FALSE;
			a->sync_value[side][0] = active ? x : 0; a->sync_value[side][1] = active ? y : 0;
		}
	}
	olfx_trace("xrSyncActions"); return XR_SUCCESS;
}
OLFX_FN(xrEnumerateBoundSourcesForAction)(XrSession s, const XrBoundSourcesForActionEnumerateInfo *ei, uint32_t cap, uint32_t *count, XrPath *p)
{
	if (s != (XrSession)&g_sess || !ei || ei->type != XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO || !count)
		return XR_ERROR_VALIDATION_FAILURE;
	action_t *a = (action_t *)ei->action; if (!a) return XR_ERROR_HANDLE_INVALID;
	*count = (uint32_t)a->nbind; if (!cap) return XR_SUCCESS;
	if (cap < (uint32_t)a->nbind) return XR_ERROR_SIZE_INSUFFICIENT;
	if (!p && a->nbind) return XR_ERROR_VALIDATION_FAILURE;
	for (int i = 0; i < a->nbind; ++i) { XrResult r = olfx_string_to_path(a->binds[i], &p[i]); if (r != XR_SUCCESS) return r; }
	return XR_SUCCESS;
}
OLFX_FN(xrApplyHapticFeedback)(XrSession s, const XrHapticActionInfo *i, const XrHapticBaseHeader *h) { (void)s; (void)i; (void)h; return XR_SUCCESS; }
OLFX_FN(xrStopHapticFeedback)(XrSession s, const XrHapticActionInfo *i) { (void)s; (void)i; return XR_SUCCESS; }

static float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
static float dist(const olfx_hand *h, int a, int b)
{
	float dx = h->j[a][0] - h->j[b][0], dy = h->j[a][1] - h->j[b][1], dz = h->j[a][2] - h->j[b][2];
	return sqrtf(dx*dx + dy*dy + dz*dz);
}
// Joint indices (XR_EXT_hand_tracking): palm 0, thumb tip 5, index tip 10, middle tip 15, ring tip 20, little tip 25.
static float g_pinch_close = 0.012f, g_pinch_range = 0.035f;     // metres between thumb tip and index tip: fully pinched / fully open
void olfx_xr_set_pinch(float close, float range) { g_pinch_close = close; g_pinch_range = range > 0.005f ? range : 0.005f; }
float olfx_xr_hand_pinch(const olfx_hand *h, int fingertip_joint)
{
	if (!h || !h->active || fingertip_joint < 0 || fingertip_joint >= XR_HAND_JOINT_COUNT_EXT) return 0;
	return clamp01(1.f - (dist(h, 5, fingertip_joint) - g_pinch_close) / g_pinch_range);
}
static float hand_pinch(const olfx_hand *h) { return olfx_xr_hand_pinch(h, 10); }
static float hand_fist(const olfx_hand *h)
{
	if (!h->active) return 0;
	float d = (dist(h, 15, 0) + dist(h, 20, 0) + dist(h, 25, 0)) / 3.f;
	return clamp01((0.095f - d) / 0.04f);
}

// Evaluates one binding path. Returns 1 if the path names something we provide.
static int eval_path(const char *p, float *x, float *y)
{
	int side; const char *rest;
	if (!strncmp(p, "/user/hand/left/input/", 22)) { side = 0; rest = p + 22; }
	else if (!strncmp(p, "/user/hand/right/input/", 23)) { side = 1; rest = p + 23; }
	else return 0;
	olfx_pad pad; olfx_get_pad(&pad); olfx_hand h; olfx_get_hand(side, &h);
	const int controller = pad.v[26 + side] > 0.5f;
	float trig = fmaxf(pad.v[4 + side], hand_pinch(&h)), grip = fmaxf(pad.v[6 + side], hand_fist(&h));
	*x = 0; *y = 0;
	if (!strncmp(rest, "trigger", 7)) { if (!controller && !h.active) return 0; *x = trig; if (strstr(rest, "click")) *x = trig > 0.8f; else if (strstr(rest, "touch")) *x = trig > 0.1f; return 1; }
	if (!strncmp(rest, "squeeze", 7)) { if (!controller && !h.active) return 0; *x = grip; if (strstr(rest, "click")) *x = grip > 0.8f; return 1; }
	if (!strncmp(rest, "thumbstick", 10)) {
		if (!controller) return 0;
		float sx = pad.v[side * 2], sy = pad.v[side * 2 + 1];
		if (strstr(rest, "click")) *x = pad.v[13 + side]; else if (strstr(rest, "touch")) *x = (fabsf(sx) + fabsf(sy)) > 0.05f;
		else if (!strcmp(rest, "thumbstick/x")) *x = sx; else if (!strcmp(rest, "thumbstick/y")) *x = sy; else { *x = sx; *y = sy; }
		return 1;
	}
	static const struct { const char *n; int side; int idx; } btn[] = { { "x/", 0, 10 }, { "y/", 0, 11 }, { "a/", 1, 8 }, { "b/", 1, 9 }, { "menu/", 0, 12 }, { "system/", 1, 12 } };
	for (unsigned k = 0; k < sizeof btn / sizeof btn[0]; k++)
		if (!strncmp(rest, btn[k].n, strlen(btn[k].n))) { if (!controller) return 0; if (btn[k].side == side || !strncmp(btn[k].n, "menu", 4)) *x = pad.v[btn[k].idx]; return 1; }
	if (!strncmp(rest, "grip/pose", 9) || !strncmp(rest, "grip_surface/pose", 17) || !strncmp(rest, "aim/pose", 8))
		return h.active || (controller && pad.v[24 + side] > 0.5f);
	if (!strncmp(rest, "pinch_ext/pose", 14) || !strncmp(rest, "poke_ext/pose", 13))
		return h.active || (controller && pad.v[24 + side] > 0.5f);
	if (!strncmp(rest, "pinch_ext/value", 15)) {
		if (!h.active && !controller) return 0;
		*x = h.active ? hand_pinch(&h) : pad.v[4 + side]; return 1;
	}
	if (!strncmp(rest, "pinch_ext/ready_ext", 19)) {
		*x = (h.active || controller) ? 1.0f : 0.0f; return h.active || controller;
	}
	if (!strncmp(rest, "aim_activate_ext/value", 22)) {
		if (!h.active && !controller) return 0;
		*x = h.active ? hand_pinch(&h) : pad.v[4 + side]; return 1;
	}
	if (!strncmp(rest, "aim_activate_ext/ready_ext", 26)) {
		*x = (h.active || controller) ? 1.0f : 0.0f; return h.active || controller;
	}
	if (!strncmp(rest, "grasp_ext/value", 15)) {
		if (!h.active && !controller) return 0;
		*x = h.active ? hand_fist(&h) : pad.v[6 + side]; return 1;
	}
	if (!strncmp(rest, "grasp_ext/ready_ext", 19)) {
		*x = (h.active || controller) ? 1.0f : 0.0f; return h.active || controller;
	}
	if (!strncmp(rest, "thumbrest/touch", 15)) return controller;
	return 0;        // Unknown paths must not make an action appear active.
}

// Combines all bindings of an action, restricted to one hand when subaction is given.
static int eval_action(const action_t *a, XrPath sub, float *x, float *y)
{
	const char *prefix = sub ? olfx_path_str(sub) : NULL; size_t pl = prefix ? strlen(prefix) : 0; int any = 0;
	*x = 0; *y = 0;
	for (int b = 0; b < a->nbind; b++) {
		if (pl && strncmp(a->binds[b], prefix, pl)) continue;
		float bx, by; if (!eval_path(a->binds[b], &bx, &by)) continue;
		any = 1; if (fabsf(bx) > fabsf(*x)) *x = bx; if (fabsf(by) > fabsf(*y)) *y = by;
	}
	return any;
}

static int action_known(const action_t *a)
{
	for (int i = 0; i < g_action_count; ++i) if (g_actions[i] == a) return 1;
	return 0;
}

static int action_side_index(XrPath sub)
{
	const char *p = sub ? olfx_path_str(sub) : "";
	if (strstr(p, "/left")) return 1; if (strstr(p, "/right")) return 2; return 0;
}
OLFX_FN(xrGetActionStateBoolean)(XrSession s, const XrActionStateGetInfo *gi, XrActionStateBoolean *st)
{
	if (s != (XrSession)&g_sess || !gi || !st || gi->type != XR_TYPE_ACTION_STATE_GET_INFO) return XR_ERROR_VALIDATION_FAILURE;
	action_t *a = (action_t *)gi->action; if (!action_known(a)) return XR_ERROR_HANDLE_INVALID;
	if (a->type != XR_ACTION_TYPE_BOOLEAN_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
	int side = action_side_index(gi->subactionPath); st->isActive = a->sync_active[side]; st->currentState = a->sync_value[side][0] > 0.5f ? XR_TRUE : XR_FALSE;
	st->changedSinceLastSync = a->sync_changed[side]; st->lastChangeTime = a->sync_last_change[side]; return XR_SUCCESS;
}
OLFX_FN(xrGetActionStateFloat)(XrSession s, const XrActionStateGetInfo *gi, XrActionStateFloat *st)
{
	if (s != (XrSession)&g_sess || !gi || !st || gi->type != XR_TYPE_ACTION_STATE_GET_INFO) return XR_ERROR_VALIDATION_FAILURE;
	action_t *a = (action_t *)gi->action; if (!action_known(a)) return XR_ERROR_HANDLE_INVALID;
	if (a->type != XR_ACTION_TYPE_FLOAT_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
	int side = action_side_index(gi->subactionPath); st->isActive = a->sync_active[side]; st->currentState = a->sync_value[side][0];
	st->changedSinceLastSync = a->sync_changed[side]; st->lastChangeTime = a->sync_last_change[side]; return XR_SUCCESS;
}
OLFX_FN(xrGetActionStateVector2f)(XrSession s, const XrActionStateGetInfo *gi, XrActionStateVector2f *st)
{
	if (s != (XrSession)&g_sess || !gi || !st || gi->type != XR_TYPE_ACTION_STATE_GET_INFO) return XR_ERROR_VALIDATION_FAILURE;
	action_t *a = (action_t *)gi->action; if (!action_known(a)) return XR_ERROR_HANDLE_INVALID;
	if (a->type != XR_ACTION_TYPE_VECTOR2F_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
	int side = action_side_index(gi->subactionPath); st->isActive = a->sync_active[side]; st->currentState.x = a->sync_value[side][0]; st->currentState.y = a->sync_value[side][1];
	st->changedSinceLastSync = a->sync_changed[side]; st->lastChangeTime = a->sync_last_change[side]; return XR_SUCCESS;
}
static int hand_of(const action_t *a, XrPath sub, int *pose_kind)
{
	const char *s = sub ? olfx_path_str(sub) : ""; *pose_kind = 0;
	for (int b = 0; b < a->nbind; b++) {
		const char *p = a->binds[b];
		if (*s && strncmp(p, s, strlen(s))) continue;
		if (strstr(p, "/aim/pose")) *pose_kind = 1;
		else if (strstr(p, "/pinch_ext/pose")) *pose_kind = 2;
		else if (strstr(p, "/poke_ext/pose")) *pose_kind = 3;
	}
	if (strstr(s, "left")) return 0; if (strstr(s, "right")) return 1;
	for (int b = 0; b < a->nbind; b++) { if (strstr(a->binds[b], "/left/")) return 0; if (strstr(a->binds[b], "/right/")) return 1; }
	return 1;
}
OLFX_FN(xrGetActionStatePose)(XrSession s, const XrActionStateGetInfo *gi, XrActionStatePose *st)
{
	if (s != (XrSession)&g_sess || !gi || !st || gi->type != XR_TYPE_ACTION_STATE_GET_INFO) return XR_ERROR_VALIDATION_FAILURE;
	action_t *a = (action_t *)gi->action; if (!action_known(a)) return XR_ERROR_HANDLE_INVALID;
	if (a->type != XR_ACTION_TYPE_POSE_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
	int pose_kind; (void)hand_of(a, gi->subactionPath, &pose_kind);
	int side = action_side_index(gi->subactionPath);
	st->isActive = a->sync_active[side] ? XR_TRUE : XR_FALSE;
	return XR_SUCCESS;
}
OLFX_FN(xrCreateActionSpace)(XrSession s, const XrActionSpaceCreateInfo *ci, XrSpace *out)
{
	if (s != (XrSession)&g_sess || !ci || !out || ci->type != XR_TYPE_ACTION_SPACE_CREATE_INFO) return XR_ERROR_VALIDATION_FAILURE;
	action_t *a = (action_t *)ci->action; if (!action_known(a)) return XR_ERROR_HANDLE_INVALID;
	if (a->type != XR_ACTION_TYPE_POSE_INPUT) return XR_ERROR_ACTION_TYPE_MISMATCH;
	olfx_space *sp = calloc(1, sizeof *sp); if (!sp) return XR_ERROR_OUT_OF_MEMORY;
	sp->is_action = 1; sp->offset = ci->poseInActionSpace; sp->magic = OLFX_SPACE_MAGIC; sp->session = s;
	sp->hand = hand_of(a, ci->subactionPath, &sp->pose_kind); *out = (XrSpace)sp; return XR_SUCCESS;
}

const olfx_entry olfx_input_table[] = {
	OLFX_E(xrCreateActionSet), OLFX_E(xrDestroyActionSet), OLFX_E(xrCreateAction), OLFX_E(xrDestroyAction),
	OLFX_E(xrSuggestInteractionProfileBindings), OLFX_E(xrAttachSessionActionSets), OLFX_E(xrGetCurrentInteractionProfile), OLFX_E(xrSyncActions),
	OLFX_E(xrEnumerateBoundSourcesForAction), OLFX_E(xrApplyHapticFeedback), OLFX_E(xrStopHapticFeedback), OLFX_E(xrGetActionStateBoolean),
	OLFX_E(xrGetActionStateFloat), OLFX_E(xrGetActionStateVector2f), OLFX_E(xrGetActionStatePose), OLFX_E(xrCreateActionSpace),
};
const int olfx_input_n = (int)(sizeof olfx_input_table / sizeof olfx_input_table[0]);
