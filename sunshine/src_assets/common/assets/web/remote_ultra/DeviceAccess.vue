<script setup>
import { ref } from 'vue'
import { apiFetch } from '../fetch_utils'
import { durations, isKept, offeredLevels } from './access.js'

const props = defineProps({
  client: {
    type: Object,
    required: true,
  },
  platform: String,
})
const emit = defineEmits(['changed'])
const failed = ref(false)
const newEnd = ref('')

/**
 * @brief Change what the device may do or until when.
 *
 * @param {object} change `access` or `expires_in`.
 */
async function update(change) {
  try {
    const response = await apiFetch('./api/clients/update', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ uuid: props.client.uuid, ...change }),
    })
    failed.value = !response.ok || (await response.json()).status !== true
  } catch (e) {
    console.error('Could not change the access', e)
    failed.value = true
  }
  emit('changed')
}

/**
 * @brief Set the chosen end, counted from now. The list goes back to its title.
 */
function renew() {
  const seconds = newEnd.value
  newEnd.value = ''
  update({ expires_in: seconds })
}
</script>

<template>
  <div class="d-flex flex-wrap align-items-center gap-2 mt-1">
    <select class="form-select form-select-sm w-auto"
            :aria-label="`${$t('remote_ultra.access_level')}: ${client.name}`"
            :value="client.access"
            @change="update({ access: $event.target.value })">
      <option v-for="level in offeredLevels(platform, client.access)" :key="level" :value="level">{{ $t(`remote_ultra.access_${level}`) }}</option>
    </select>
    <span class="badge text-bg-warning" v-if="client.expired">{{ $t('remote_ultra.access_expired') }}</span>
    <small v-else-if="client.expires_at">
      {{ $t('remote_ultra.access_until') }} {{ new Date(client.expires_at * 1000).toLocaleString() }}
    </small>
    <select class="form-select form-select-sm w-auto"
            :aria-label="`${$t('remote_ultra.access_renew')}: ${client.name}`"
            v-model="newEnd">
      <option value="" disabled>{{ $t('remote_ultra.access_renew') }}</option>
      <option v-for="duration in durations" :key="duration.name" :value="duration.seconds">
        {{ $t(`remote_ultra.access_${duration.name}`) }}
      </option>
    </select>
    <button type="button" class="btn btn-secondary btn-sm"
            :aria-label="`${$t('_common.apply')}: ${client.name}`"
            :disabled="newEnd === ''"
            @click="renew">{{ $t('_common.apply') }}</button>
    <small v-if="client.access === 'gamepad' || (client.access === 'full' && client.expires_at)">{{ $t(`remote_ultra.access_${client.access}_warning`) }}</small>
    <small class="w-100" v-if="isKept(client) && !client.enabled">{{ $t(`remote_ultra.access_left${client.before_leaving ? '' : '_off'}`) }}</small>
    <small class="text-danger" role="alert" v-if="failed">{{ $t('remote_ultra.access_failed') }}</small>
  </div>
</template>
