<script setup>
import { onBeforeUnmount, onMounted, ref } from 'vue'

defineProps({
  /** Whether every device is to be removed. */
  all: Boolean,
})
defineEmits(['cancel', 'confirm'])
const question = ref(null)
const opener = document.activeElement

onMounted(() => question.value.focus())
onBeforeUnmount(() => opener?.focus())
</script>

<template>
  <div class="alert alert-warning text-body mt-2 mb-0">
    <p ref="question" tabindex="-1">{{ $t(`remote_ultra.access_remove_${all ? 'all_' : ''}warning`) }}</p>
    <div class="d-flex flex-wrap gap-2">
      <button type="button" class="btn btn-secondary" @click="$emit('cancel')">{{ $t('_common.cancel') }}</button>
      <button type="button" class="btn btn-danger" @click="$emit('confirm')">{{ $t(all ? 'troubleshooting.unpair_all' : 'remote_ultra.access_remove') }}</button>
    </div>
  </div>
</template>
