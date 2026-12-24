<script setup>
import { onBeforeUnmount, onMounted, ref } from 'vue'
import { apiFetch } from '../fetch_utils'

const changedMeanwhile = ['exists', 'unavailable']
const addressFor = { v4: 'external_ip', v6: 'ipv6' }

const invite = ref(null)
const network = ref(null)
const error = ref('')
const unanswered = ref(false)
const copied = ref('')
const busy = ref(false)
const linkField = ref(null)

let timer
let latest = 0
let unmounted = false

/**
 * @brief Read a part of the state of the host.
 *
 * @param {string} url Address.
 * @return {Promise<object>} Answer.
 */
async function read(url) {
  const response = await apiFetch(url, { method: 'GET', signal: AbortSignal.timeout(10000) })
  if (!response.ok) {
    throw new Error(`HTTP ${response.status}`)
  }
  return response.json()
}

/**
 * @brief Read the invitation, and again later while the host offers them.
 */
async function load() {
  clearTimeout(timer)
  const current = ++latest
  try {
    const answer = await read('./api/invite')
    const reported = answer.available ? await read('./api/remote-ultra/network') : null
    if (current !== latest) {
      return
    }
    if (answer.link !== invite.value?.link) {
      copied.value = ''
    }
    invite.value = answer
    network.value = reported
    unanswered.value = false
  } catch (e) {
    if (current !== latest) {
      return
    }
    console.error('Could not read the invitation', e)
    unanswered.value = true
  }
  if (invite.value?.available) {
    timer = setTimeout(load, 5000)
  }
}

/**
 * @brief Make a link or cancel it.
 *
 * @param {string} method `POST` or `DELETE`.
 */
async function change(method) {
  if (busy.value) {
    return
  }
  busy.value = true
  error.value = ''
  // An answer from before the change must not come after it.
  clearTimeout(timer)
  latest++
  try {
    const response = await apiFetch('./api/invite', {
      method,
      headers: { 'Content-Type': 'application/json' },
      body: '{}',
      signal: AbortSignal.timeout(10000),
    })
    if (!response.ok) {
      const refusal = (await response.json()).error
      error.value = refusal === 'certificate' ? 'invite_error_certificate' : changedMeanwhile.includes(refusal) ? 'account_error_changed' : 'account_error_failed'
    }
  } catch (e) {
    console.error('Could not change the invitation', e)
    error.value = 'account_error_failed'
  }
  if (!unmounted) {
    await load()
  }
  busy.value = false
}

/**
 * @brief Copy the link, or select it where the browser doesn't allow that.
 */
async function copy() {
  try {
    await navigator.clipboard.writeText(invite.value.link)
    copied.value = 'invite_copied'
  } catch {
    linkField.value.select()
    copied.value = 'invite_copy_failed'
  }
}

onMounted(load)

onBeforeUnmount(() => {
  unmounted = true
  latest++
  clearTimeout(timer)
})
</script>

<template>
  <div class="card my-4" v-if="invite?.available">
    <div class="card-body">
      <h2 id="invite">{{ $t('remote_ultra.invite') }}</h2>
      <p>{{ $t('remote_ultra.invite_desc') }}</p>

      <template v-if="invite.link">
        <label class="form-label" for="invite-link">{{ $t('remote_ultra.invite_link') }}</label>
        <div class="input-group">
          <input class="form-control font-monospace" id="invite-link" type="text" readonly ref="linkField" :value="invite.link">
          <button type="button" class="btn btn-primary" id="invite-copy" @click="copy">{{ $t('remote_ultra.invite_copy') }}</button>
        </div>
        <div class="form-text" role="status">{{ copied && $t(`remote_ultra.${copied}`) }}</div>
        <p id="invite-left">
          {{ $t('remote_ultra.invite_left') }}
          {{ Math.floor(invite.expires_in / 3600) }} h {{ Math.floor(invite.expires_in % 3600 / 60) }} min.
          {{ $t('remote_ultra.invite_restart') }}
        </p>
        <div class="alert alert-warning text-body" id="invite-disconnected" v-if="!invite.connected">{{ $t('remote_ultra.invite_disconnected') }}</div>
      </template>

      <h3 class="h5">{{ $t('remote_ultra.invite_reach') }}</h3>
      <div class="mb-3" id="invite-network" v-if="network">
        <div class="alert alert-warning text-body mb-0" v-if="network.v4 === 'off'">{{ $t('remote_ultra.invite_off') }}</div>
        <template v-else>
          <div v-for="family in ['v4', 'v6']" :key="family">
            <strong>{{ $t(`remote_ultra.network_${family}`) }}:</strong>
            {{ $t(network[family] === 'manual' ? 'remote_ultra.invite_v4_manual' : `remote_ultra.network_${family}_${network[family]}`) }}
            <code v-if="network[addressFor[family]]">{{ network[addressFor[family]] }}</code>
          </div>
          <div v-if="network.double_nat">{{ $t('remote_ultra.network_double_nat') }}</div>
          <div class="form-text">{{ $t('remote_ultra.network_note') }} {{ $t('remote_ultra.invite_needs') }}</div>
        </template>
      </div>

      <button type="button" class="btn btn-primary" id="invite-make" :class="{ disabled: busy }" :aria-disabled="busy" v-if="!invite.link" @click="change('POST')">
        {{ $t('remote_ultra.invite_make') }}
      </button>
      <button type="button" class="btn btn-danger" id="invite-cancel" :class="{ disabled: busy }" :aria-disabled="busy" v-else @click="change('DELETE')">
        {{ $t('remote_ultra.invite_cancel') }}
      </button>
      <div class="form-text">{{ $t('remote_ultra.invite_cancel_desc') }}</div>
      <p class="mt-3 mb-0" id="invite-elsewhere">{{ $t('remote_ultra.invite_elsewhere') }}</p>

      <div role="alert">
        <div class="alert alert-danger mt-3 mb-0" v-if="error">{{ $t(`remote_ultra.${error}`) }}</div>
        <div class="alert alert-danger mt-3 mb-0" v-if="unanswered">{{ $t('remote_ultra.account_unanswered') }}</div>
      </div>
    </div>
  </div>
</template>
