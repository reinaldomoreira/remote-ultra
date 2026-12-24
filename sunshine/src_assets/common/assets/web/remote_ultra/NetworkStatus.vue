<script setup>
defineProps({
  /** What `./api/remote-ultra/network` answered. */
  status: {
    type: Object,
    required: true,
  },
})

const addressFor = { v4: 'external_ip', v6: 'ipv6' }
</script>

<template>
  <div v-for="family in ['v4', 'v6']" :key="family">
    <strong>{{ $t(`remote_ultra.network_${family}`) }}:</strong>
    {{ $t(`remote_ultra.network_${family}_${status[family]}`) }}
    <code v-if="status[addressFor[family]]">{{ status[addressFor[family]] }}</code>
  </div>
  <div v-if="status.double_nat">{{ $t('remote_ultra.network_double_nat') }}</div>
  <div v-if="status.conflicts.length">
    {{ $t('remote_ultra.network_conflict') }} {{ status.conflicts.join(', ') }}
  </div>
  <div class="form-text">{{ $t('remote_ultra.network_note') }}</div>
</template>
