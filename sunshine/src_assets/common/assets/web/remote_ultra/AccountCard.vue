<script setup>
import { computed, nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { apiFetch } from '../fetch_utils'

const reasons = ['expired', 'ended', 'nobody', 'unreachable', 'not_saved']
const refusals = ['bad_code', 'certificate', 'not_saved']
const changedMeanwhile = ['joined', 'joining', 'not_joined', 'not_joining', 'unavailable']
const problems = ['unsaved', 'recovery', 'certificate']
const kinds = ['host', 'client']

const emit = defineEmits(['changed'])
const account = ref(null)
const code = ref('')
const error = ref('')
const unanswered = ref(false)
const leaving = ref(false)
const busy = ref(false)
const card = ref(null)
const title = ref(null)
const codeField = ref(null)

let timer
let latest = 0
let unmounted = false

/** What the card shows: `idle`, `looking`, `compare`, `waiting`, `failed`, `joined`, `unreadable` or `leave`. */
const view = computed(() => {
  if (!account.value?.available) {
    return ''
  }
  const { joined, join, problems: found } = account.value
  if (!joined && join) {
    return join.state
  }
  if (!joined && !found.includes('unreadable')) {
    return 'idle'
  }
  return leaving.value ? 'leave' : joined ? 'joined' : 'unreadable'
})
/** Not `disabled`, which would take the focus from the button that was pressed. */
const whileBusy = computed(() => ({ class: { disabled: busy.value }, 'aria-disabled': busy.value }))
const isJoining = computed(() => ['looking', 'compare', 'waiting'].includes(view.value))

/**
 * @brief Get the key of the sentence that describes the view.
 *
 * @return {string} Translation key.
 */
const titleKey = computed(() => {
  if (view.value !== 'failed') {
    return `remote_ultra.account_${view.value}`
  }
  const reason = account.value.join.reason
  return `remote_ultra.account_failed_${reasons.includes(reason) ? reason : 'other'}`
})

/**
 * @brief Send a request that surely ends.
 *
 * @param {string} url Address.
 * @param {object} [options] Options of fetch.
 * @return {Promise<Response>} Answer.
 */
function request(url, options) {
  return apiFetch(url, { ...options, signal: AbortSignal.timeout(10000) })
}

/**
 * @brief Read the account, and again later while that is of use.
 */
async function load() {
  clearTimeout(timer)
  const current = ++latest
  try {
    const response = await request('./api/account')
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`)
    }
    const answer = await response.json()
    if (current !== latest) {
      return
    }
    account.value = answer
    unanswered.value = false
  } catch (e) {
    if (current !== latest) {
      return
    }
    console.error('Could not read the account', e)
    unanswered.value = true
  }
  if (view.value && (isJoining.value || !document.hidden)) {
    timer = setTimeout(load, isJoining.value ? 1000 : 5000)
  }
}

/**
 * @brief Change the account and read it again.
 *
 * @param {string} action Last part of the route.
 * @param {object} [body] What to send.
 */
async function act(action, body = {}) {
  if (busy.value) {
    return
  }
  busy.value = true
  const before = view.value
  error.value = ''
  // An answer from before the change must not come after it.
  clearTimeout(timer)
  latest++
  try {
    const response = await request(`./api/account/${action}`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
    })
    if (response.ok) {
      code.value = ''
      leaving.value = false
    } else {
      const refusal = (await response.json()).error
      error.value = refusals.includes(refusal) ? refusal : changedMeanwhile.includes(refusal) ? 'changed' : 'failed'
    }
  } catch (e) {
    console.error('Could not change the account', e)
    error.value = 'failed'
  }
  if (!unmounted) {
    await load()
  }
  // The answer got lost, but the change was made.
  if (error.value === 'failed' && view.value !== before) {
    error.value = ''
  }
  // A refused one has already unpaired the devices.
  if (action === 'leave' && error.value) {
    emit('changed')
  }
  busy.value = false
}

/**
 * @brief Ask whether to leave, or stop asking.
 *
 * @param {boolean} value Whether to ask.
 */
function askToLeave(value) {
  if (!busy.value) {
    error.value = ''
    leaving.value = value
  }
}

/**
 * @brief Stop reading while nobody looks at the page, and start again.
 */
function onVisibilityChange() {
  if (document.hidden) {
    if (!isJoining.value) {
      clearTimeout(timer)
    }
  } else if (view.value && !busy.value) {
    load()
  }
}

watch(view, async (now, before) => {
  if (now !== 'leave') {
    leaving.value = false
  }
  if (!busy.value) {
    error.value = ''
  }
  // Somebody who is using another part of the page stays there.
  const active = document.activeElement
  if (before && now && (active === document.body || card.value.contains(active))) {
    await nextTick()
    const target = now === 'idle' ? codeField.value : title.value
    target?.focus()
  }
})

// The account pairs and removes devices, which the page lists too.
watch(() => account.value && `${account.value.joined} ${account.value.list_version}`, (now, before) => {
  if (before) {
    emit('changed')
  }
})

onMounted(() => {
  document.addEventListener('visibilitychange', onVisibilityChange)
  load()
})

onBeforeUnmount(() => {
  unmounted = true
  latest++
  clearTimeout(timer)
  document.removeEventListener('visibilitychange', onVisibilityChange)
})
</script>

<template>
  <div class="card my-4" ref="card" v-if="view">
    <div class="card-body">
      <h2 id="account">{{ $t('remote_ultra.account') }}</h2>
      <div aria-live="polite">
        <p ref="title" tabindex="-1" :class="{ 'alert alert-danger': view === 'failed' || view === 'unreadable' }">{{ $t(titleKey) }}</p>
        <template v-if="view === 'compare'">
          <div class="display-4 fw-bold text-center text-nowrap mb-3" id="account-digits">
            <span aria-hidden="true">{{ account.join.digits.slice(0, 3) }} {{ account.join.digits.slice(3) }}</span>
            <span class="visually-hidden">{{ [...account.join.digits].join(' ') }}</span>
          </div>
          <p>{{ $t('remote_ultra.account_compare_desc') }}</p>
        </template>
        <template v-if="view === 'joined'">
          <p id="account-connection">{{ $t(`remote_ultra.account_${account.connected ? 'connected' : 'disconnected'}`) }}</p>
          <div class="alert alert-warning text-body" v-for="problem in problems.filter(name => account.problems.includes(name))" :key="problem">
            {{ $t(`remote_ultra.account_problem_${problem}`) }}
          </div>
        </template>
      </div>

      <form v-if="view === 'idle'" @submit.prevent="act('join', { code })">
        <label class="form-label" for="account-code">{{ $t('remote_ultra.account_code') }}</label>
        <div class="d-flex flex-wrap gap-2">
          <input class="form-control font-monospace" style="max-width: 20rem" id="account-code" type="text"
                 ref="codeField" v-model="code" placeholder="7KQM-4XWT-9RBC-2HNP-VD5E"
                 autocomplete="off" autocapitalize="characters" spellcheck="false"
                 :aria-invalid="error === 'bad_code'" aria-describedby="account-code-desc">
          <button type="submit" v-bind="whileBusy" class="btn btn-primary">{{ $t('remote_ultra.account_join') }}</button>
        </div>
        <div class="form-text" id="account-code-desc">{{ $t('remote_ultra.account_code_desc') }}</div>
      </form>

      <template v-if="view === 'joined'">
        <h3 class="h5" id="account-devices">{{ $t('remote_ultra.account_devices') }}</h3>
        <ul class="list-group mb-3" aria-labelledby="account-devices">
          <li class="list-group-item text-break" v-for="(device, index) in account.devices" :key="index">
            <bdi>{{ device.name || $t('remote_ultra.account_no_name') }}</bdi>
            <span class="badge text-bg-primary ms-2" v-if="device.this">{{ $t('remote_ultra.account_this') }}</span>
            <small class="d-block">{{ $t(`remote_ultra.account_kind_${kinds.includes(device.kind) ? device.kind : 'other'}`) }}</small>
          </li>
        </ul>
      </template>

      <div class="d-flex flex-wrap gap-2">
        <button type="button" v-bind="whileBusy" class="btn btn-primary" v-if="view === 'compare'" @click="act('join/confirm')">{{ $t('remote_ultra.account_same') }}</button>
        <button type="button" v-bind="whileBusy" class="btn btn-secondary" v-if="isJoining" @click="act('join/cancel')">
          {{ $t(view === 'compare' ? 'remote_ultra.account_not_same' : '_common.cancel') }}
        </button>
        <button type="button" v-bind="whileBusy" class="btn btn-primary" v-if="view === 'failed'" @click="act('join/cancel')">{{ $t('remote_ultra.account_retry') }}</button>
        <button type="button" v-bind="whileBusy" class="btn btn-danger" v-if="view === 'joined' || view === 'unreadable'" @click="askToLeave(true)">{{ $t('remote_ultra.account_leave_button') }}</button>
        <template v-if="view === 'leave'">
          <button type="button" v-bind="whileBusy" class="btn btn-secondary" @click="askToLeave(false)">{{ $t('_common.cancel') }}</button>
          <button type="button" v-bind="whileBusy" class="btn btn-danger" @click="act('leave')">{{ $t('remote_ultra.account_leave_button') }}</button>
        </template>
      </div>

      <div role="alert">
        <div class="alert alert-danger mt-3 mb-0" v-if="error">{{ $t(`remote_ultra.account_error_${error}`) }}</div>
        <div class="alert alert-danger mt-3 mb-0" v-if="unanswered">{{ $t('remote_ultra.account_unanswered') }}</div>
      </div>
    </div>
  </div>
</template>
