<script setup>
import { computed, onMounted, ref, watch } from 'vue'
import { apiFetch } from '../fetch_utils'
import { durations, offeredLevels } from './access.js'

/** Access chosen for the device that is pairing, or null until the owner says whose it is. */
const model = defineModel({ type: Object, default: null })

const props = defineProps({
  /** Whether it can't be the owner's own device, as when it came through an invitation link. */
  guestOnly: Boolean,
})

const who = ref('')
const access = ref('view')
const expiresIn = ref(durations[0].seconds)
const platform = ref('')

onMounted(async () => {
  try {
    platform.value = (await (await apiFetch('./api/config', { method: 'GET' })).json()).platform
    if (!offeredLevels(platform.value).includes(access.value)) {
      access.value = 'view'
    }
  } catch (e) {
    console.error('Could not tell the system of the host', e)
  }
})

const isGuest = computed(() => props.guestOnly || who.value === 'guest')
const choice = computed(() => {
  if (!isGuest.value && who.value === 'own') {
    return { access: 'full', expires_in: 0 }
  }
  return isGuest.value ? { access: access.value, expires_in: expiresIn.value } : null
})

watch(choice, value => {
  model.value = value
}, { immediate: true })

// The page clears the choice once it was used or another request is selected
watch(model, value => {
  if (value === null) {
    who.value = ''
    access.value = 'view'
    expiresIn.value = durations[0].seconds
    model.value = choice.value
  }
})
</script>

<template>
  <fieldset class="mb-4">
    <legend class="fs-6">{{ $t(guestOnly ? 'remote_ultra.access_guest' : 'remote_ultra.access_who') }}</legend>
    <div class="form-check" v-if="!guestOnly">
      <input class="form-check-input" type="radio" id="access-own" value="own" v-model="who" required>
      <label class="form-check-label" for="access-own">{{ $t('remote_ultra.access_own') }}</label>
    </div>
    <div class="form-check" v-if="!guestOnly">
      <input class="form-check-input" type="radio" id="access-guest" value="guest" v-model="who" required>
      <label class="form-check-label" for="access-guest">{{ $t('remote_ultra.access_guest') }}</label>
    </div>
    <div v-if="isGuest" class="mt-2">
      <label for="access-level" class="form-label">{{ $t('remote_ultra.access_level') }}</label>
      <select id="access-level" class="form-select" v-model="access">
        <option v-for="level in offeredLevels(platform)" :key="level" :value="level">{{ $t(`remote_ultra.access_${level}`) }}</option>
      </select>
      <label for="access-duration" class="form-label mt-2">{{ $t('remote_ultra.access_duration') }}</label>
      <select id="access-duration" class="form-select" v-model="expiresIn">
        <option v-for="duration in durations" :key="duration.name" :value="duration.seconds">
          {{ $t(`remote_ultra.access_${duration.name}`) }}
        </option>
      </select>
      <div v-if="access !== 'view'" class="alert alert-warning mt-2 mb-0" id="access-warning">
        {{ $t(`remote_ultra.access_${access}_warning`) }}
      </div>
    </div>
  </fieldset>
</template>
