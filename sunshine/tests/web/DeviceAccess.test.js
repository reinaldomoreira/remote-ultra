import { mount, flushPromises } from '@vue/test-utils'
import { afterEach, describe, expect, it, vi } from 'vitest'

vi.mock('../../src_assets/common/assets/web/Navbar.vue', () => ({
  default: { template: '<div />' },
}))

import Pin from '../../src_assets/common/assets/web/Pin.vue'
import ConnectionLog from '../../src_assets/common/assets/web/remote_ultra/ConnectionLog.vue'
import DeviceAccess from '../../src_assets/common/assets/web/remote_ultra/DeviceAccess.vue'
import en from '../../src_assets/common/assets/web/public/assets/locale/en.json'

const translate = key => key.split('.').reduce((node, part) => node?.[part], en) ?? `missing: ${key}`

/**
 * @brief Mount a component with English texts and a fake host.
 *
 * @param {object} component Component to mount.
 * @param {Function} answer Gives the body of the answer to (url, options).
 * @param {object} props Component properties.
 * @return {Promise<object>} Mounted wrapper.
 */
async function mountWith(component, answer, props = {}) {
  vi.stubGlobal('fetch', vi.fn(async (url, options) => ({ ok: true, status: 200, json: async () => answer(url, options) })))
  const wrapper = mount(component, {
    props,
    global: { mocks: { $t: translate }, provide: { i18n: { t: translate } } },
  })
  await flushPromises()
  return wrapper
}

/**
 * @brief Get the body of the last POST.
 *
 * @return {object} Parsed body.
 */
function lastPost() {
  return JSON.parse(fetch.mock.calls.filter(([, options]) => options?.method === 'POST').at(-1)[1].body)
}

afterEach(() => {
  vi.unstubAllGlobals()
})

describe('pairing page', () => {
  const pairing = { id: 'a'.repeat(32), name: 'Phone', address: '192.0.2.1' }
  const host = (_url, options) => options?.method === 'POST' ? { status: true } : { pairings: [pairing] }

  it('does not pair before the owner says whose device it is', async () => {
    const wrapper = await mountWith(Pin, host)
    expect(wrapper.get('button[type="submit"]').element.disabled).toBe(true)
    await wrapper.get('#access-own').setValue()
    expect(wrapper.get('button[type="submit"]').element.disabled).toBe(false)
    wrapper.unmount()
  })

  it('gives a guest view only for 2 hours unless told otherwise', async () => {
    const wrapper = await mountWith(Pin, host)
    await wrapper.get('#access-guest').setValue()
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    expect(lastPost()).toMatchObject({ access: 'view', expires_in: 7200 })
    wrapper.unmount()
  })

  it('gives an own device full control without an end', async () => {
    const wrapper = await mountWith(Pin, host)
    await wrapper.get('#access-own').setValue()
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    expect(lastPost()).toMatchObject({ access: 'full', expires_in: 0 })
    wrapper.unmount()
  })

  it('warns about a guest with full control', async () => {
    const wrapper = await mountWith(Pin, host)
    await wrapper.get('#access-guest').setValue()
    expect(wrapper.find('#access-warning').exists()).toBe(false)
    await wrapper.get('#access-level').setValue('full')
    expect(wrapper.get('#access-warning').text()).toBe(en.remote_ultra.access_full_warning)
    wrapper.unmount()
  })
})

describe('access of a paired device', () => {
  const client = { uuid: 'u', name: 'Phone', access: 'view', expires_at: 1, expired: true }

  it('changes only the level', async () => {
    const wrapper = await mountWith(DeviceAccess, () => ({ status: true }), { client })
    await wrapper.findAll('select')[0].setValue('gamepad')
    await flushPromises()
    expect(lastPost()).toEqual({ uuid: 'u', access: 'gamepad' })
    expect(wrapper.emitted('changed')).toHaveLength(1)
  })

  it('sets a new end only when told to apply it', async () => {
    const wrapper = await mountWith(DeviceAccess, () => ({ status: true }), { client })
    expect(wrapper.get('button').element.disabled).toBe(true)
    await wrapper.findAll('select')[1].setValue('7200')
    await flushPromises()
    expect(fetch).not.toHaveBeenCalled()
  })

  it('renews access that ended', async () => {
    const wrapper = await mountWith(DeviceAccess, () => ({ status: true }), { client })
    expect(wrapper.text()).toContain(en.remote_ultra.access_expired)
    await wrapper.findAll('select')[1].setValue('86400')
    await wrapper.get('button').trigger('click')
    await flushPromises()
    expect(lastPost()).toEqual({ uuid: 'u', expires_in: 86400 })
  })

  it('says when the host refused the change', async () => {
    const wrapper = await mountWith(DeviceAccess, () => ({ status: false }), { client })
    await wrapper.findAll('select')[0].setValue('full')
    await flushPromises()
    expect(wrapper.get('[role="alert"]').text()).toBe(en.remote_ultra.access_failed)
  })

  it.each([
    ['that leaving the account switched it off', { enabled: false, before_leaving: true }, en.remote_ultra.access_left],
    ['that it stays off after joining again', { enabled: false, before_leaving: false }, en.remote_ultra.access_left_off],
    ['nothing of the account once it is on', { enabled: true, before_leaving: true }, null],
    ['nothing of the account if it never kept the device', { enabled: false }, null],
  ])('says %s', async (_description, state, expected) => {
    const wrapper = await mountWith(DeviceAccess, () => ({}), { client: { ...client, ...state } })
    const shown = [en.remote_ultra.access_left, en.remote_ultra.access_left_off].filter(text => wrapper.text().includes(text))
    expect(shown).toEqual(expected ? [expected] : [])
  })
})

describe('levels of a Mac host, which has no gamepads', () => {
  const levels = select => select.findAll('option').map(option => option.element.value)

  it('are view and full for a new guest', async () => {
    const wrapper = await mountWith(Pin, url => url === './api/config' ? { platform: 'macos' } : { pairings: [{ id: 'a' }] })
    await wrapper.get('#access-guest').setValue()
    expect(levels(wrapper.get('#access-level'))).toEqual(['view', 'full'])
    wrapper.unmount()
  })

  it('drop a choice made before the host told its system', async () => {
    let answer
    const system = new Promise(resolve => { answer = resolve })
    const wrapper = await mountWith(Pin, url => url === './api/config' ? system : { pairings: [{ id: 'a' }] })
    await wrapper.get('#access-guest').setValue()
    await wrapper.get('#access-level').setValue('gamepad')
    answer({ platform: 'macos' })
    await flushPromises()
    expect(wrapper.get('#access-level').element.value).toBe('view')
    wrapper.unmount()
  })

  it.each([['view', ['view', 'full']], ['gamepad', ['view', 'gamepad', 'full']]])('include the one a device with "%s" has', async (access, expected) => {
    const client = { uuid: 'u', name: 'Phone', access }
    const wrapper = await mountWith(DeviceAccess, () => ({}), { client, platform: 'macos' })
    expect(levels(wrapper.findAll('select')[0])).toEqual(expected)
  })
})

describe('connection record', () => {
  it('shows the latest entry first', async () => {
    const entry = { time: 1, name: 'Phone', address: '192.0.2.1', level: 'view' }
    const wrapper = await mountWith(ConnectionLog, () => ({
      connections: [{ ...entry, event: 'connected', duration: 0 }, { ...entry, event: 'ended', duration: 3725 }],
    }))
    const rows = wrapper.findAll('tbody tr')
    expect(rows[0].text()).toContain('1:02:05')
    expect(rows[1].text()).toContain(en.remote_ultra.connections_connected)
    expect(wrapper.text()).not.toContain('missing:')
  })

  it('says when the access was already over', async () => {
    const wrapper = await mountWith(ConnectionLog, () => ({
      connections: [{ time: 1, name: 'Phone', address: '', level: 'full', event: 'changed', duration: -1 }],
    }))
    expect(wrapper.get('tbody tr').text()).toContain(en.remote_ultra.access_expired)
  })

  it('says when the device was switched off', async () => {
    const wrapper = await mountWith(ConnectionLog, () => ({
      connections: [{ time: 1, name: 'Phone', address: '', level: 'none', event: 'changed', duration: 0 }],
    }))
    expect(wrapper.get('tbody tr').text()).toContain(en.remote_ultra.access_none)
  })
})
