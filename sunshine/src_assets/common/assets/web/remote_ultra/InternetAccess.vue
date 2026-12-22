<script setup>
import { computed, onMounted, ref } from 'vue'
import Checkbox from '../Checkbox.vue'

const props = defineProps({
  config: {
    type: Object,
    required: true,
  },
})

/**
 * @brief Tell whether a saved boolean option is on.
 *
 * @param {unknown} value Value in any of the forms the configuration file accepts.
 * @return {boolean} Whether it is on.
 */
function isOn(value) {
  return ['true', '1', 'enabled', 'enable', 'yes', 'on'].includes(`${value}`.toLowerCase())
}

const upnp = computed({
  get: () => props.config.upnp,
  set: value => {
    props.config.upnp = value
    // Behind carrier-grade NAT only IPv6 can be reached. Off leaves it alone: it may serve the LAN or a VPN.
    if (isOn(value)) {
      props.config.address_family = 'both'
    }
  },
})

const status = ref(null)
const addressFor = { v4: 'external_ip', v6: 'ipv6' }

onMounted(async () => {
  try {
    const response = await fetch('./api/remote-ultra/network')
    if (response.ok) {
      status.value = await response.json()
    }
  } catch (e) {
    console.error('Could not read the network status', e)
  }
})
</script>

<template>
  <div class="mb-3">
    <Checkbox id="upnp" locale-prefix="config" v-model="upnp" default="false"></Checkbox>

    <div class="card mt-2" id="network_status" v-if="status && status.v4 !== 'off'">
      <div class="card-body">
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
      </div>
    </div>

    <Checkbox class="mt-3"
              id="pair_from_internet"
              locale-prefix="config"
              v-model="config.pair_from_internet"
              default="false"
    ></Checkbox>
  </div>
</template>
