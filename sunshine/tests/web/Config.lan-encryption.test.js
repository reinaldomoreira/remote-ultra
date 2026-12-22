import { flushPromises, shallowMount } from '@vue/test-utils'
import { afterEach, describe, expect, it, vi } from 'vitest'

vi.mock('../../src_assets/common/assets/web/fetch_utils', () => ({
  apiFetch: vi.fn(() => Promise.resolve({ status: 200 })),
}))
vi.mock('../../src_assets/common/assets/web/Navbar.vue', () => ({ default: { template: '<nav />' } }))

import Config from '../../src_assets/common/assets/web/Config.vue'
import { apiFetch } from '../../src_assets/common/assets/web/fetch_utils'

async function openSettings(saved) {
  vi.stubGlobal('fetch', vi.fn(() => Promise.resolve({ json: () => Promise.resolve({ platform: 'windows', ...saved }) })))
  const wrapper = shallowMount(Config, { global: { mocks: { $t: key => key } } })
  await flushPromises()
  return wrapper
}

afterEach(() => {
  vi.unstubAllGlobals()
  vi.clearAllMocks()
})

describe('LAN encryption setting', () => {
  // The host reports text; a default filled in by the page is a number
  it.each([['0'], [0]])('keeps %j when saving, so the host does not fall back to its default', async (mode) => {
    const wrapper = await openSettings({ lan_encryption_mode: mode })
    await wrapper.vm.save()
    expect(JSON.parse(apiFetch.mock.calls[0][1].body).lan_encryption_mode).toBe(mode)
  })

  it('shows encryption for supported clients when nothing is configured', async () => {
    const wrapper = await openSettings({})
    expect(wrapper.vm.config.lan_encryption_mode).toBe(1)
  })
})
