<script setup>
import { computed, onMounted, ref } from 'vue'
import Checkbox from '../Checkbox.vue'
import NetworkStatus from './NetworkStatus.vue'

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
        <NetworkStatus :status="status"></NetworkStatus>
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
