<script setup>
import { onMounted, ref } from 'vue'

const connections = ref([])
const failed = ref(false)

/**
 * @brief Read the record again.
 */
async function load() {
  try {
    const response = await fetch('./api/connections')
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`)
    }
    connections.value = (await response.json()).connections.reverse()
    failed.value = false
  } catch (e) {
    console.error('Could not read the connection record', e)
    failed.value = true
  }
}

onMounted(load)
defineExpose({ load })

/**
 * @brief Format a duration.
 *
 * @param {number} seconds Duration.
 * @return {string} Hours, minutes and seconds.
 */
function format(seconds) {
  const two = value => String(value).padStart(2, '0')
  return `${Math.floor(seconds / 3600)}:${two(Math.floor(seconds / 60) % 60)}:${two(seconds % 60)}`
}
</script>

<template>
  <div class="card my-4">
    <div class="card-body">
      <h2 id="connections">{{ $t('remote_ultra.connections') }}</h2>
      <p>{{ $t('remote_ultra.connections_desc') }}</p>
      <div class="alert alert-danger" v-if="failed">{{ $t('remote_ultra.connections_failed') }}</div>
      <p v-else-if="connections.length === 0"><em>{{ $t('remote_ultra.connections_none') }}</em></p>
      <div v-else class="table-responsive" style="max-height: 24rem">
        <table class="table table-sm">
          <thead>
            <tr>
              <th scope="col" v-for="column in ['time', 'device', 'event', 'address', 'access', 'duration']" :key="column">
                {{ $t(`remote_ultra.connections_${column}`) }}
              </th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="(entry, index) in connections" :key="index">
              <td>{{ new Date(entry.time * 1000).toLocaleString() }}</td>
              <td>{{ entry.name }}</td>
              <td>{{ $t(`remote_ultra.connections_${entry.event}`) }}</td>
              <td>{{ entry.address }}</td>
              <td>{{ $t(`remote_ultra.access_${entry.level}`) }}</td>
              <td>{{ entry.duration < 0 ? $t('remote_ultra.access_expired') : entry.event === 'ended' || entry.duration > 0 ? format(entry.duration) : '' }}</td>
            </tr>
          </tbody>
        </table>
      </div>
    </div>
  </div>
</template>
