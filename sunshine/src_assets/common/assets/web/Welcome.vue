<template>
  <Navbar-Simple></Navbar-Simple>
  <Notification></Notification>
  <main id="content" class="container" role="main">
    <h1 class="my-4">{{ $t('welcome.greeting') }}</h1>
    <div class="d-flex gap-4 align-items-start">
      <div class="card">
        <div class="card-body">
          <p>{{ $t('remote_ultra.first_password') }}</p>
          <p>{{ $t('remote_ultra.first_password_command') }}</p>
          <code>sunshine --creds &lt;username&gt; &lt;password&gt;</code>
        </div>
      </div>
      <div>
        <Resource-Card></Resource-Card>
      </div>
    </div>
  </main>
</template>

<script>
  import ResourceCard from './ResourceCard.vue'
  import Notification from './Notification.vue'
  import NavbarSimple from './NavbarSimple.vue'

  export default {
    components: {
      ResourceCard,
      Notification,
      NavbarSimple,
    },
  }
</script>
