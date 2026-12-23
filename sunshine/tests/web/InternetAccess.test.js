import { flushPromises, mount } from '@vue/test-utils'
import { afterEach, describe, expect, it, vi } from 'vitest'

import InternetAccess from '../../src_assets/common/assets/web/remote_ultra/InternetAccess.vue'

/**
 * @brief Mount the switch with a network status answered by the host.
 *
 * @param {object} config Configuration to edit.
 * @param {object} status Fields of the status that differ from "off".
 * @return {Promise<import('@vue/test-utils').VueWrapper>} Mounted component.
 */
async function mountWith(config, status = {}) {
  vi.stubGlobal('fetch', vi.fn().mockResolvedValue({
    ok: true,
    json: async () => ({ v4: 'off', v6: 'none', external_ip: '', ipv6: '', double_nat: false, conflicts: [], ...status }),
  }))
  const wrapper = mount(InternetAccess, { props: { config }, global: { mocks: { $t: key => key } } })
  await flushPromises()
  return wrapper
}

afterEach(() => vi.unstubAllGlobals())

describe('internet access', () => {
  it('turns IPv6 on with port mapping and leaves it on', async () => {
    const config = { upnp: 'disabled', address_family: 'ipv4', pair_from_internet: 'disabled' }
    const wrapper = await mountWith(config)

    await wrapper.get('#upnp').setValue(true)
    expect(config).toMatchObject({ upnp: 'enabled', address_family: 'both', pair_from_internet: 'disabled' })

    await wrapper.get('#upnp').setValue(false)
    expect(config).toMatchObject({ upnp: 'disabled', address_family: 'both' })
  })

  it('shows no status while it is off', async () => {
    const wrapper = await mountWith({ upnp: 'disabled', pair_from_internet: 'disabled' })
    expect(wrapper.find('#network_status').exists()).toBe(false)
    expect(wrapper.find('#pair_from_internet').exists()).toBe(true)
  })

  it('shows the state, the address and the ports in use', async () => {
    const wrapper = await mountWith(
      { upnp: 'enabled', pair_from_internet: 'disabled' },
      { v4: 'unmapped', v6: 'pinholed', ipv6: '2001:db8::1', conflicts: ['TCP 47989'] },
    )
    const text = wrapper.get('#network_status').text()
    expect(text).toContain('remote_ultra.network_v4_unmapped')
    expect(text).toContain('remote_ultra.network_v6_pinholed')
    expect(text).toContain('2001:db8::1')
    expect(text).toContain('TCP 47989')
  })
})
