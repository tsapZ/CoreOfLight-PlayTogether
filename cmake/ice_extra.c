
// --- Core of Light's co-op add-on -------------------------------------------------------------------------------------
// Not libjuice's: put here by cmake/PatientIce.cmake. The connection's socket is libjuice's own, and only a packet that
// leaves through it opens the router for the friend's PC; src/net/ice_extra.h says what each function is for. An agent is
// found by its local UDP port. Order of the locks: coop_mutex, then the connection's, then coop_heard_mutex.

#define COOP_SLOTS 64

typedef struct coop_slot {
	juice_agent_t *agent;
	uint16_t port;
	int heard; // coop_heard_mutex
} coop_slot_t;

static mutex_t coop_mutex = MUTEX_INITIALIZER;
static mutex_t coop_heard_mutex = MUTEX_INITIALIZER; // also for every change of a slot's agent
static coop_slot_t coop_slots[COOP_SLOTS];

static void coop_ice_add(juice_agent_t *agent, uint16_t port) {
	mutex_lock(&coop_mutex);
	for (int i = 0; i < COOP_SLOTS; ++i) {
		if (coop_slots[i].agent == NULL) {
			mutex_lock(&coop_heard_mutex);
			coop_slots[i].port = port;
			coop_slots[i].heard = 0;
			coop_slots[i].agent = agent;
			mutex_unlock(&coop_heard_mutex);
			break;
		}
	}
	mutex_unlock(&coop_mutex);
}

static void coop_ice_remove(juice_agent_t *agent) {
	mutex_lock(&coop_mutex);
	mutex_lock(&coop_heard_mutex);
	for (int i = 0; i < COOP_SLOTS; ++i) {
		if (coop_slots[i].agent == agent)
			coop_slots[i].agent = NULL;
	}
	mutex_unlock(&coop_heard_mutex);
	mutex_unlock(&coop_mutex);
}

// On the agent's own thread, with the connection's lock held: no coop_mutex here (the order above).
static void coop_ice_heard(juice_agent_t *agent) {
	mutex_lock(&coop_heard_mutex);
	for (int i = 0; i < COOP_SLOTS; ++i) {
		if (coop_slots[i].agent == agent)
			++coop_slots[i].heard;
	}
	mutex_unlock(&coop_heard_mutex);
}

static coop_slot_t *coop_ice_find(uint16_t port) {
	for (int i = 0; i < COOP_SLOTS; ++i) {
		if (coop_slots[i].agent != NULL && coop_slots[i].port == port)
			return coop_slots + i;
	}
	return NULL;
}

int coop_ice_send(uint16_t local_port, uint32_t ip, uint16_t port, const void *data, int size) {
	addr_record_t to;
	memset(&to, 0, sizeof(to));
	struct sockaddr_in *sin = (struct sockaddr_in *)&to.addr;
	sin->sin_family = AF_INET;
	sin->sin_addr.s_addr = htonl(ip);
	sin->sin_port = htons(port);
	to.len = sizeof(*sin);
	to.socktype = SOCK_DGRAM;

	int ret = -1;
	mutex_lock(&coop_mutex);
	coop_slot_t *slot = coop_ice_find(local_port);
	if (slot && slot->agent->conn_impl)
		ret = conn_send(slot->agent, &to, (const char *)data, (size_t)size, 0);
	mutex_unlock(&coop_mutex);
	return ret;
}

int coop_ice_check(uint16_t local_port, void *buffer, int size) {
	int written = -1;
	mutex_lock(&coop_mutex);
	coop_slot_t *slot = coop_ice_find(local_port);
	if (slot && slot->agent->conn_impl) {
		juice_agent_t *agent = slot->agent;
		conn_lock(agent);
		if (*agent->remote.ice_ufrag != '\0' && *agent->remote.ice_pwd != '\0' &&
		    agent->mode != AGENT_MODE_UNKNOWN) {
			stun_message_t msg;
			memset(&msg, 0, sizeof(msg));
			msg.msg_class = STUN_CLASS_REQUEST;
			msg.msg_method = STUN_METHOD_BINDING;
			juice_random(msg.transaction_id, STUN_TRANSACTION_ID_SIZE);
			snprintf(msg.credentials.username, STUN_MAX_USERNAME_LEN, "%s:%s",
			         agent->remote.ice_ufrag, agent->local.ice_ufrag);
			if (agent->mode == AGENT_MODE_CONTROLLING) {
				msg.has_ice_controlling = true;
				msg.ice_controlling = agent->ice_tiebreaker;
			} else {
				msg.has_ice_controlled = true;
				msg.ice_controlled = agent->ice_tiebreaker;
			}
			msg.priority =
			    ice_compute_priority(ICE_CANDIDATE_TYPE_PEER_REFLEXIVE, AF_INET, 1, 0, false);
			written = stun_write(buffer, (size_t)size, &msg, agent->remote.ice_pwd);
		}
		conn_unlock(agent);
	}
	mutex_unlock(&coop_mutex);
	return written;
}

int coop_ice_pairs(uint16_t local_port, coop_ice_pair_t *pairs, int max, int *heard) {
	int count = -1;
	mutex_lock(&coop_mutex);
	coop_slot_t *slot = coop_ice_find(local_port);
	if (slot && slot->agent->conn_impl) {
		juice_agent_t *agent = slot->agent;
		conn_lock(agent);
		count = 0;
		for (int i = 0; i < agent->candidate_pairs_count && count < max; ++i) {
			const ice_candidate_pair_t *pair = agent->candidate_pairs + i;
			pairs[count].type = (int)pair->remote->type;
			pairs[count].ipv6 = pair->remote->resolved.addr.ss_family == AF_INET6;
			pairs[count].answered = pair->state == ICE_CANDIDATE_PAIR_STATE_SUCCEEDED;
			++count;
		}
		mutex_lock(&coop_heard_mutex);
		*heard = slot->heard;
		mutex_unlock(&coop_heard_mutex);
		conn_unlock(agent);
	}
	mutex_unlock(&coop_mutex);
	return count;
}
