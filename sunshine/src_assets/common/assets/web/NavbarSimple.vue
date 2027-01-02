<template>
  <nav class="navbar navbar-sunshine">
    <div class="container-fluid">
      <span class="navbar-brand" :title="name">
        <img src="/images/logo-sunshine-45.png" height="45" :alt="name">
      </span>
      <ThemeToggle/>
    </div>
  </nav>
</template>

<script>
import ThemeToggle from './ThemeToggle.vue'
import { name } from './remote_ultra/brand.js'

export default {
  components: {
    ThemeToggle,
  },
  data() {
    return { name }
  },
}
</script>
