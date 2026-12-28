'use strict';
'require view';
'require form';
'require rpc';

var callApplyQos = rpc.declare({ object: 'xc220', method: 'qos_apply', expect: {} });
var callApplyFilter = rpc.declare({ object: 'xc220', method: 'pon_filter_apply', expect: {} });

return view.extend({
	render: function() {
		var m, s, o;

		m = new form.Map('xc220_voip', _('FXS1 VoIP (Si32192), Hardware QDMA QoS & Switch Protection'),
			_('Native FXS1 G.711 SIP daemon and EN7528 hardware QDMA QoS / loop-detect / PON MAC filter settings.'));

		s = m.section(form.NamedSection, 'sip', 'sip', _('FXS1 Native SIP Account (xc220-sipd)'));
		s.anonymous = false;
		s.addremove = false;
		s.option(form.Flag, 'enabled', _('Enable FXS1 SIP Daemon'));
		o = s.option(form.Value, 'server', _('SIP Domain / Registrar'));
		o.placeholder = 'tn.ims.airtel.in';
		o = s.option(form.Value, 'port', _('SIP Port'));
		o.datatype = 'port';
		o.default = '5060';
		o = s.option(form.Value, 'outbound_proxy', _('Outbound Proxy List (optional)'));
		o.placeholder = '10.2.8.179,10.2.8.195';
		o.description = _('Optional comma-separated IMS SBC/proxy IPv4 addresses (with optional :port) for Route: ;lr and automatic failover.');
		o = s.option(form.Value, 'username', _('Username / Phone Number'));
		o.placeholder = '+91XXXXXXXXXX';
		o = s.option(form.Value, 'auth_user', _('Auth Username (optional)'));
		o.placeholder = '+91XXXXXXXXXX@tn.ims.airtel.in';
		o.description = _('Optional SIP Digest auth username if different from Username.');
		o = s.option(form.Value, 'password', _('Password'));
		o.password = true;
		o = s.option(form.ListValue, 'codec', _('Preferred G.711 Codec'));
		o.value('pcma', 'PCMA (G.711 A-law)');
		o.value('pcmu', 'PCMU (G.711 u-law)');
		o = s.option(form.ListValue, 'caller_id', _('Caller ID Format'));
		o.value('fsk', 'FSK (Bellcore MDMF)');
		o.value('dtmf', 'DTMF (ETSI/India)');
		o.value('none', 'Disabled');
		o.default = 'fsk';
		o = s.option(form.Value, 'dial_timeout', _('Inter-digit Dial Timeout (s)'));
		o.datatype = 'uinteger';
		o.default = '4';
		o = s.option(form.Value, 'interface', _('Bound Network Interface'));
		o.placeholder = 'voip';
		o.description = _('Optional logical or Linux interface (e.g. voip) for simultaneous Internet + VoIP.');
		o = s.option(form.Value, 'reg_expires', _('SIP REGISTER Expires (s)'));
		o.datatype = 'range(60,3600)';
		o.default = '180';
		o = s.option(form.Value, 'keepalive_interval', _('SIP Keep-Alive Interval (s)'));
		o.datatype = 'range(0,300)';
		o.default = '30';

		return m.render();
	},

	handleSaveApply: function(ev) {
		return this.super('handleSaveApply', ev).then(function() {
			return Promise.all([callApplyQos(), callApplyFilter()]);
		});
	}
});
