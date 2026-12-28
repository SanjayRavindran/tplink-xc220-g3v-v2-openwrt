'use strict';
'require view';
'require form';
'require rpc';
'require uci';
'require ui';

var callIspStatus = rpc.declare({ object: 'xc220', method: 'isp_status', expect: {} });
var callIspApply = rpc.declare({ object: 'xc220', method: 'isp_apply', params: ['id'], expect: {} });
var callIspClone = rpc.declare({ object: 'xc220', method: 'isp_clone', params: ['src', 'dst', 'name'], expect: {} });
var callIspCapture = rpc.declare({ object: 'xc220', method: 'isp_capture', params: ['id', 'name'], expect: {} });

function fmtAddrList(arr) {
	if (!Array.isArray(arr) || !arr.length)
		return '—';
	return arr.map(function(a) {
		return a.mask != null ? (a.address + '/' + a.mask) : a.address;
	}).join(', ');
}

function sanitizeId(raw) {
	return (raw || '').trim().replace(/[^A-Za-z0-9_]/g, '_').replace(/^_+|_+$/g, '').slice(0, 48);
}

function makeStatusBox(st) {
	st = st || {};
	var xpon = st.xpon || {};
	var wan = st.wan || {};
	var voip = st.voip || {};

	var activeLabel = st.active_name
		? (st.active_name + ' (' + st.active_profile + ')')
		: (st.active_profile || _('None applied'));

	var xponSummary = (xpon.mode || '—').toUpperCase()
		+ (xpon.enabled ? '' : ' [' + _('TX disabled') + ']')
		+ (xpon.state ? ' · ' + xpon.state : '')
		+ (xpon.serial ? ' · SN ' + xpon.serial : '')
		+ (xpon.pon_mac ? ' · ' + xpon.pon_mac : '');

	var wanSummary = (wan.proto || '—').toUpperCase()
		+ (wan.device ? ' (' + wan.device + ')' : '')
		+ ' · ' + (wan.up ? _('UP') : _('DOWN'))
		+ ' · IPv4 ' + fmtAddrList(wan.ipv4)
		+ (wan.wan6_up ? ' · IPv6 ' + fmtAddrList(wan.ipv6) : '');

	var voipSummary;
	if (!voip.enabled) {
		voipSummary = _('Disabled');
	} else {
		voipSummary = (voip.registered ? _('REGISTERED') : _('UNREGISTERED'))
			+ (voip.reg_status ? ' (' + voip.reg_status + ')' : '')
			+ (voip.iface_device ? ' · ' + voip.iface_device + ' ' + fmtAddrList(voip.ipv4) : '')
			+ (voip.server ? ' · ' + voip.server : '')
			+ (voip.outbound_proxy ? ' via ' + voip.outbound_proxy : '');
	}

	return E('table', { 'class': 'table' }, [
		E('tr', { 'class': 'tr' }, [
			E('td', { 'class': 'td left', 'style': 'width:24%;font-weight:bold' }, _('Active ISP Profile')),
			E('td', { 'class': 'td left' }, [
				E('span', { 'style': st.active_profile ? 'font-weight:bold;color:#1b7e3c' : '' }, activeLabel)
			])
		]),
		E('tr', { 'class': 'tr' }, [
			E('td', { 'class': 'td left', 'style': 'font-weight:bold' }, _('xPON Optical / Identity')),
			E('td', { 'class': 'td left' }, xponSummary)
		]),
		E('tr', { 'class': 'tr' }, [
			E('td', { 'class': 'td left', 'style': 'font-weight:bold' }, _('Internet WAN')),
			E('td', { 'class': 'td left' }, wanSummary)
		]),
		E('tr', { 'class': 'tr' }, [
			E('td', { 'class': 'td left', 'style': 'font-weight:bold' }, _('VoIP / FXS1 SIP')),
			E('td', { 'class': 'td left' }, voipSummary)
		])
	]);
}

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('xc220_isp'),
			callIspStatus().catch(function() { return {}; })
		]);
	},

	refreshStatus: function(container) {
		return callIspStatus().then(function(st) {
			container.innerHTML = '';
			container.appendChild(makeStatusBox(st));
			return st;
		}).catch(function() {
			return {};
		});
	},

	render: function(data) {
		var self = this;
		var initStatus = data[1] || {};
		var activeId = uci.get('xc220_isp', 'globals', 'active_profile') || initStatus.active_profile || '';

		var statusContainer = E('div', { 'id': 'xc220-isp-status' }, [ makeStatusBox(initStatus) ]);

		var headerBox = E('div', { 'class': 'cbi-section' }, [
			E('h3', {}, _('Live ISP & xPON Status')),
			statusContainer,
			E('div', { 'class': 'right', 'style': 'margin-top:8px' }, [
				E('button', {
					'class': 'btn cbi-button',
					'click': function() {
						self.refreshStatus(statusContainer);
					}
				}, _('Refresh Status')),
				' ',
				E('button', {
					'class': 'btn cbi-button cbi-button-action',
					'click': function() {
						var idInput = E('input', { 'class': 'cbi-input-text', 'placeholder': 'my_captured_isp' });
						var nameInput = E('input', { 'class': 'cbi-input-text', 'placeholder': _('Captured ISP Profile') });
						ui.showModal(_('Capture Current Running Config'), [
							E('p', {}, _('Saves the current live xPON, WAN/VoIP network, and SIP daemon settings into an ISP profile.')),
							E('div', { 'class': 'cbi-value' }, [
								E('label', { 'class': 'cbi-value-title' }, _('Profile ID')),
								E('div', { 'class': 'cbi-value-field' }, [ idInput ])
							]),
							E('div', { 'class': 'cbi-value' }, [
								E('label', { 'class': 'cbi-value-title' }, _('Display Name')),
								E('div', { 'class': 'cbi-value-field' }, [ nameInput ])
							]),
							E('div', { 'class': 'right', 'style': 'margin-top:12px' }, [
								E('button', { 'class': 'btn', 'click': ui.hideModal }, _('Cancel')),
								' ',
								E('button', {
									'class': 'btn cbi-button-positive',
									'click': function() {
										var cid = sanitizeId(idInput.value);
										if (!cid) {
											ui.addNotification(null, E('p', {}, _('Enter a valid alphanumeric Profile ID.')), 'warning');
											return;
										}
										ui.hideModal();
										callIspCapture(cid, nameInput.value.trim()).then(function(res) {
											if (res && res.ok) {
												ui.addNotification(null, E('p', {}, _('Captured profile: ') + cid), 'info');
												window.location.reload();
											} else {
												ui.addNotification(null, E('p', {}, _('Capture failed: ') + ((res && res.error) || 'unknown')), 'error');
											}
										});
									}
								}, _('Capture'))
							])
						]);
					}
				}, _('Capture Running Config'))
			])
		]);

		var m, s, o;
		m = new form.Map('xc220_isp', _('Multi-ISP One-Click Profiles'),
			_('Manage multiple GPON and EPON ISP profiles (xPON identity, Internet WAN, and VoIP/SIP). Save edits first or click Apply ISP to switch xPON mode, VLANs, PPPoE/DHCP, firewall zone, and FXS1 SIP in one click.'));

		s = m.section(form.GridSection, 'profile', _('Saved ISP Profiles'));
		s.addremove = true;
		s.anonymous = false;
		s.nodescriptions = true;
		s.sortable = false;

		s.tab('general', _('General'));
		s.tab('xpon', _('xPON (GPON / EPON)'));
		s.tab('wan', _('Internet WAN'));
		s.tab('voip', _('VoIP / SIP'));

		/* ---- Summary columns in the main table ---- */
		o = s.taboption('general', form.Value, 'name', _('ISP Name'));
		o.rmempty = false;
		o.modalonly = false;

		o = s.option(form.DummyValue, '_xpon_summary', _('xPON'));
		o.modalonly = false;
		o.textvalue = function(section_id) {
			var mode = (uci.get('xc220_isp', section_id, 'xpon_mode') || 'gpon').toUpperCase();
			var sn = uci.get('xc220_isp', section_id, 'serial') || '';
			var loid = uci.get('xc220_isp', section_id, 'loid') || '';
			var mac = uci.get('xc220_isp', section_id, 'pon_mac') || '';
			var parts = [ mode ];
			if (sn) parts.push('SN:' + sn);
			else if (loid) parts.push('LOID:' + loid);
			if (mac) parts.push(mac);
			return parts.join(' · ');
		};

		o = s.option(form.DummyValue, '_wan_summary', _('Internet WAN'));
		o.modalonly = false;
		o.textvalue = function(section_id) {
			var proto = (uci.get('xc220_isp', section_id, 'wan_proto') || 'dhcp').toUpperCase();
			var vlan = uci.get('xc220_isp', section_id, 'wan_vlan') || '';
			var mtu = uci.get('xc220_isp', section_id, 'wan_mtu') || '';
			return proto + (vlan ? ' VLAN ' + vlan : ' Untagged') + (mtu ? ' (' + mtu + ')' : '');
		};

		o = s.option(form.DummyValue, '_voip_summary', _('VoIP / SIP'));
		o.modalonly = false;
		o.textvalue = function(section_id) {
			var en = uci.get('xc220_isp', section_id, 'voip_enabled') == '1';
			if (!en) return _('Off');
			var vlan = uci.get('xc220_isp', section_id, 'voip_vlan') || '';
			var srv = uci.get('xc220_isp', section_id, 'voip_sip_server') || '';
			return (vlan ? 'VLAN ' + vlan : 'WAN') + (srv ? ' · ' + srv : '');
		};

		o = s.option(form.DummyValue, '_active', _('Active'));
		o.modalonly = false;
		o.rawhtml = true;
		o.textvalue = function(section_id) {
			if (section_id === activeId)
				return '<span style="background:#1b7e3c;color:#fff;padding:2px 7px;border-radius:3px;font-size:11px;font-weight:bold">ACTIVE</span>';
			return '—';
		};

		/* ---- Row actions: Apply ISP + Clone + Edit + Delete ---- */
		s.renderRowActions = function(section_id) {
			var orig = form.GridSection.prototype.renderRowActions.apply(this, [ section_id ]);
			var btnApply = E('button', {
				'class': 'cbi-button cbi-button-apply',
				'title': _('Apply this ISP profile (xPON + WAN + VoIP)'),
				'click': ui.createHandlerFn(this, function() {
					var label = uci.get('xc220_isp', section_id, 'name') || section_id;
					ui.showModal(_('Applying ISP Profile…'), [
						E('p', { 'class': 'spinning' }, _('Switching xPON, WAN, firewall, and VoIP/SIP to ') + label + '…')
					]);
					var dirty = Object.keys(uci.changes() || {}).length > 0;
					var saveP = dirty ? m.save(null, true).then(function() { return uci.apply(); }).catch(function() {}) : Promise.resolve();
					return saveP.then(function() {
						return callIspApply(section_id);
					}).then(function(res) {
						ui.hideModal();
						if (res && res.ok) {
							activeId = section_id;
							ui.addNotification(null, E('p', {},
								_('Applied profile: ') + (res.name || section_id) +
								' [' + (res.xpon ? res.xpon.mode.toUpperCase() : '') +
								', ' + (res.network ? res.network.wan_proto.toUpperCase() + ' ' + res.network.wan_device : '') +
								', VoIP ' + (res.voip && res.voip.enabled ? res.voip.sipd : 'off') + ']'), 'info');
							window.setTimeout(function() { window.location.reload(); }, 800);
						} else {
							ui.addNotification(null, E('p', {}, _('Failed to apply profile: ') + ((res && res.error) || 'unknown')), 'error');
						}
					}).catch(function(err) {
						ui.hideModal();
						ui.addNotification(null, E('p', {}, _('Apply error: ') + err), 'error');
					});
				})
			}, _('Apply ISP'));

			var btnClone = E('button', {
				'class': 'cbi-button cbi-button-neutral',
				'title': _('Clone this profile'),
				'click': function() {
					var idInput = E('input', { 'class': 'cbi-input-text', 'value': sanitizeId(section_id + '_copy') });
					var nameInput = E('input', { 'class': 'cbi-input-text', 'value': (uci.get('xc220_isp', section_id, 'name') || section_id) + ' (Copy)' });
					ui.showModal(_('Clone Profile: ') + section_id, [
						E('div', { 'class': 'cbi-value' }, [
							E('label', { 'class': 'cbi-value-title' }, _('New Profile ID')),
							E('div', { 'class': 'cbi-value-field' }, [ idInput ])
						]),
						E('div', { 'class': 'cbi-value' }, [
							E('label', { 'class': 'cbi-value-title' }, _('New Display Name')),
							E('div', { 'class': 'cbi-value-field' }, [ nameInput ])
						]),
						E('div', { 'class': 'right', 'style': 'margin-top:12px' }, [
							E('button', { 'class': 'btn', 'click': ui.hideModal }, _('Cancel')),
							' ',
							E('button', {
								'class': 'btn cbi-button-positive',
								'click': function() {
									var dst = sanitizeId(idInput.value);
									if (!dst) {
										ui.addNotification(null, E('p', {}, _('Enter a valid alphanumeric Profile ID.')), 'warning');
										return;
									}
									ui.hideModal();
									callIspClone(section_id, dst, nameInput.value.trim()).then(function(res) {
										if (res && res.ok) {
											ui.addNotification(null, E('p', {}, _('Cloned to ') + dst), 'info');
											window.location.reload();
										} else {
											ui.addNotification(null, E('p', {}, _('Clone failed: ') + ((res && res.error) || 'unknown')), 'error');
										}
									});
								}
							}, _('Clone'))
						])
					]);
				}
			}, _('Clone'));

			var td = orig.lastChild || orig;
			if (td && td.insertBefore) {
				td.insertBefore(btnClone, td.firstChild);
				td.insertBefore(btnApply, td.firstChild);
			}
			return orig;
		};

		/* ---- Modal Tab 1: General ---- */
		o = s.taboption('general', form.Value, 'notes', _('Notes'));
		o.modalonly = true;
		o.optional = true;

		/* ---- Modal Tab 2: xPON (GPON / EPON) ---- */
		o = s.taboption('xpon', form.Flag, 'xpon_enabled', _('Enable xPON Optical TX'));
		o.modalonly = true;
		o.default = '1';

		o = s.taboption('xpon', form.ListValue, 'xpon_mode', _('PON Mode'));
		o.modalonly = true;
		o.value('gpon', 'GPON (ITU-T G.984)');
		o.value('epon', 'EPON (IEEE 802.3ah / CTC)');
		o.value('auto', 'Auto-Detect (GPON / EPON)');
		o.default = 'gpon';

		o = s.taboption('xpon', form.Value, 'auto_dwell_sec', _('Auto-Detect Dwell Time (s)'));
		o.modalonly = true;
		o.datatype = 'range(5,120)';
		o.default = '15';
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'pon_mac', _('PON / LLID MAC Address'));
		o.modalonly = true;
		o.datatype = 'macaddr';
		o.placeholder = 'aa:bb:cc:dd:ee:ff';
		o.optional = true;

		/* GPON Identity */
		o = s.taboption('xpon', form.Value, 'serial', _('GPON / EPON Serial Number'));
		o.modalonly = true;
		o.placeholder = 'SROT00000000';
		o.optional = true;

		o = s.taboption('xpon', form.Value, 'vendor_id', _('Vendor ID (4 chars)'));
		o.modalonly = true;
		o.placeholder = 'SROT';
		o.optional = true;

		o = s.taboption('xpon', form.Value, 'equipment_id', _('Equipment ID'));
		o.modalonly = true;
		o.placeholder = 'AOT-4221SR';
		o.optional = true;
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'hardware_version', _('Hardware Version'));
		o.modalonly = true;
		o.placeholder = '8.0';
		o.optional = true;
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'software_version_0', _('Software Version 0'));
		o.modalonly = true;
		o.placeholder = 'AOT4221SR_R4.6';
		o.optional = true;
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'software_version_1', _('Software Version 1'));
		o.modalonly = true;
		o.placeholder = 'AOT4221SR_R4.6';
		o.optional = true;
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'gpon_password', _('GPON Password / SLID'));
		o.modalonly = true;
		o.password = true;
		o.optional = true;
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'omcc_version', _('OMCC Version'));
		o.modalonly = true;
		o.placeholder = '0xA0';
		o.optional = true;
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.ListValue, 'onu_type', _('ONU Type'));
		o.modalonly = true;
		o.value('2', 'HGU (2)');
		o.value('1', 'SFU (1)');
		o.value('0', 'Other (0)');
		o.default = '2';
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.ListValue, 'olt_profile', _('OLT Compatibility Profile'));
		o.modalonly = true;
		o.value('auto', 'auto');
		o.value('nokia-alcl', 'nokia-alcl');
		o.value('huawei-hwtc', 'huawei-hwtc');
		o.value('zte-zteg', 'zte-zteg');
		o.value('fiberhome-fhtt', 'fiberhome-fhtt');
		o.value('generic', 'generic');
		o.default = 'auto';
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'olt_profile_force', _('Force OLT Profile'));
		o.modalonly = true;
		o.placeholder = 'unspecified';
		o.optional = true;
		o.depends('xpon_mode', 'gpon');
		o.depends('xpon_mode', 'auto');

		/* EPON Identity */
		o = s.taboption('xpon', form.Value, 'loid', _('EPON LOID'));
		o.modalonly = true;
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'loid_passwd', _('EPON LOID Password'));
		o.modalonly = true;
		o.password = true;
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'epon_oui', _('EPON OUI'));
		o.modalonly = true;
		o.placeholder = '11:11:11';
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'epon_vendor_info', _('EPON Vendor Info'));
		o.modalonly = true;
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'ctc_model', _('EPON CTC Model'));
		o.modalonly = true;
		o.placeholder = 'XC22';
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'ctc_hw_ver', _('EPON CTC Hardware Version'));
		o.modalonly = true;
		o.placeholder = 'V2.0';
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'ctc_sw_ver', _('EPON CTC Software Version'));
		o.modalonly = true;
		o.placeholder = 'V2.0.0';
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Value, 'ctc_fw_ver', _('EPON CTC Firmware Version'));
		o.modalonly = true;
		o.optional = true;
		o.depends('xpon_mode', 'epon');
		o.depends('xpon_mode', 'auto');

		o = s.taboption('xpon', form.Flag, 'permissive', _('Permissive OMCI/OAM Mode'));
		o.modalonly = true;
		o.default = '1';

		o = s.taboption('xpon', form.Flag, 'fake_omci', _('Fake OMCI (Lab/Testing)'));
		o.modalonly = true;
		o.default = '0';

		o = s.taboption('xpon', form.Flag, 'dying_gasp', _('Dying Gasp'));
		o.modalonly = true;
		o.default = '1';

		/* ---- Modal Tab 3: Internet WAN ---- */
		o = s.taboption('wan', form.ListValue, 'wan_proto', _('WAN Protocol'));
		o.modalonly = true;
		o.value('pppoe', 'PPPoE');
		o.value('dhcp', 'DHCP / IPoE');
		o.value('static', 'Static IPv4');
		o.value('bridge', 'Bridge to br-lan');
		o.default = 'pppoe';

		o = s.taboption('wan', form.Value, 'wan_vlan', _('Internet VLAN ID (optional)'));
		o.modalonly = true;
		o.datatype = 'range(1,4094)';
		o.placeholder = '100';
		o.optional = true;

		o = s.taboption('wan', form.Value, 'wan_vlan_pcp', _('Internet VLAN 802.1p Priority (0–7)'));
		o.modalonly = true;
		o.datatype = 'range(0,7)';
		o.optional = true;

		o = s.taboption('wan', form.Value, 'wan_mac', _('WAN MAC Override (optional)'));
		o.modalonly = true;
		o.datatype = 'macaddr';
		o.optional = true;

		o = s.taboption('wan', form.Value, 'wan_mtu', _('MTU'));
		o.modalonly = true;
		o.datatype = 'range(576,9000)';
		o.placeholder = '1492';
		o.optional = true;

		o = s.taboption('wan', form.Value, 'wan_pppoe_user', _('PPPoE Username'));
		o.modalonly = true;
		o.depends('wan_proto', 'pppoe');

		o = s.taboption('wan', form.Value, 'wan_pppoe_pass', _('PPPoE Password'));
		o.modalonly = true;
		o.password = true;
		o.depends('wan_proto', 'pppoe');

		o = s.taboption('wan', form.Value, 'wan_ipaddr', _('Static IPv4 Address'));
		o.modalonly = true;
		o.datatype = 'ip4addr';
		o.depends('wan_proto', 'static');

		o = s.taboption('wan', form.Value, 'wan_netmask', _('Static Netmask'));
		o.modalonly = true;
		o.datatype = 'ip4addr';
		o.placeholder = '255.255.255.0';
		o.depends('wan_proto', 'static');

		o = s.taboption('wan', form.Value, 'wan_gateway', _('Static Gateway'));
		o.modalonly = true;
		o.datatype = 'ip4addr';
		o.depends('wan_proto', 'static');

		o = s.taboption('wan', form.Value, 'wan_dns', _('Static DNS Servers (space-separated)'));
		o.modalonly = true;
		o.placeholder = '1.1.1.1 8.8.8.8';
		o.optional = true;
		o.depends('wan_proto', 'static');

		o = s.taboption('wan', form.ListValue, 'wan_ipv6', _('IPv6'));
		o.modalonly = true;
		o.value('dhcpv6', 'DHCPv6 / SLAAC');
		o.value('none', 'Disabled');
		o.default = 'dhcpv6';

		/* ---- Modal Tab 4: VoIP / SIP ---- */
		o = s.taboption('voip', form.Flag, 'voip_enabled', _('Enable VoIP & FXS1 SIP'));
		o.modalonly = true;
		o.default = '0';

		o = s.taboption('voip', form.Value, 'voip_vlan', _('VoIP VLAN ID (optional)'));
		o.modalonly = true;
		o.datatype = 'range(1,4094)';
		o.placeholder = '660';
		o.optional = true;
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_vlan_pcp', _('VoIP VLAN 802.1p Priority (0–7)'));
		o.modalonly = true;
		o.datatype = 'range(0,7)';
		o.placeholder = '7';
		o.optional = true;
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_mac', _('VoIP VLAN MAC Override (optional)'));
		o.modalonly = true;
		o.datatype = 'macaddr';
		o.optional = true;
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.ListValue, 'voip_proto', _('VoIP Interface Protocol'));
		o.modalonly = true;
		o.value('dhcp', 'DHCP');
		o.value('static', 'Static IPv4 + Routes');
		o.default = 'dhcp';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Flag, 'voip_peerdns', _('Use VoIP Peer DNS'));
		o.modalonly = true;
		o.default = '0';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_ipaddr', _('VoIP IPv4 / CIDR'));
		o.modalonly = true;
		o.placeholder = '10.100.1.10/25';
		o.depends({ voip_enabled: '1', voip_proto: 'static' });

		o = s.taboption('voip', form.Value, 'voip_netmask', _('VoIP Netmask (if not CIDR)'));
		o.modalonly = true;
		o.datatype = 'ip4addr';
		o.optional = true;
		o.depends({ voip_enabled: '1', voip_proto: 'static' });

		o = s.taboption('voip', form.Value, 'voip_gateway', _('VoIP Route Gateway'));
		o.modalonly = true;
		o.datatype = 'ip4addr';
		o.placeholder = '10.100.1.1';
		o.depends({ voip_enabled: '1', voip_proto: 'static' });

		o = s.taboption('voip', form.Value, 'voip_routes', _('VoIP Static Routes (CIDRs)'));
		o.modalonly = true;
		o.placeholder = '10.0.0.0/8 10.2.8.179/32 10.2.8.195/32';
		o.optional = true;
		o.depends({ voip_enabled: '1', voip_proto: 'static' });

		o = s.taboption('voip', form.Value, 'voip_sip_server', _('SIP Domain / Registrar'));
		o.modalonly = true;
		o.placeholder = 'tn.ims.airtel.in';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_sip_port', _('SIP Port'));
		o.modalonly = true;
		o.datatype = 'port';
		o.default = '5060';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_outbound_proxy', _('Outbound Proxy List (optional)'));
		o.modalonly = true;
		o.placeholder = '10.2.8.179,10.2.8.195';
		o.optional = true;
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_sip_user', _('SIP Username / Number'));
		o.modalonly = true;
		o.placeholder = '+91XXXXXXXXXX';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_sip_auth_user', _('SIP Auth Username (optional)'));
		o.modalonly = true;
		o.placeholder = '+91XXXXXXXXXX@tn.ims.airtel.in';
		o.optional = true;
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_sip_pass', _('SIP Password'));
		o.modalonly = true;
		o.password = true;
		o.optional = true;
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_display_name', _('Display Name'));
		o.modalonly = true;
		o.default = 'XC220-FXS1';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.ListValue, 'voip_codec', _('Preferred G.711 Codec'));
		o.modalonly = true;
		o.value('pcma', 'PCMA (G.711 A-law)');
		o.value('pcmu', 'PCMU (G.711 u-law)');
		o.default = 'pcma';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_local_port', _('Local SIP Port'));
		o.modalonly = true;
		o.datatype = 'port';
		o.default = '5060';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_rtp_port', _('Local RTP Base Port'));
		o.modalonly = true;
		o.datatype = 'port';
		o.default = '10000';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_dial_timeout', _('Dial Timeout (s)'));
		o.modalonly = true;
		o.datatype = 'range(1,30)';
		o.default = '4';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_reg_expires', _('REGISTER Expires (s)'));
		o.modalonly = true;
		o.datatype = 'range(60,3600)';
		o.default = '180';
		o.depends('voip_enabled', '1');

		o = s.taboption('voip', form.Value, 'voip_keepalive', _('OPTIONS Keep-Alive Interval (s)'));
		o.modalonly = true;
		o.datatype = 'range(0,300)';
		o.default = '30';
		o.depends('voip_enabled', '1');

		return m.render().then(function(mapEl) {
			return E('div', {}, [ headerBox, mapEl ]);
		});
	}
});
