/* pitrex_join.inc — included at the end of ether4330.c when PITREX_JOIN is set (it needs
 * the driver's static functions). Joining with the FIRMWARE's own WPA supplicant.
 *
 * Plan 9 and Circle run the WPA handshake on the host (aux/wpa, hostap) and hand the chip
 * the keys. This chip's firmware has the handshake inside (its image carries wlc_wpa_sup_*),
 * so it is given the passphrase and does the rest: the sequence is the one Linux's brcmfmac
 * (with its supplicant offload) and the Pico W's cyw43-driver use for the same chip family.
 *
 *   wsec      the ciphers allowed: 0 none, 2 TKIP, 4 AES, 6 both
 *   wpaauth   0 open, 0x04 WPA-PSK, 0x80 WPA2-PSK
 */
enum { WlcSetInfra = 20, WlcSetAuth = 22, WlcSetWsec = 134, WlcSetWpaAuth = 165, WlcSetWsecPmk = 268,
       PmkIsPassphrase = 1, PmkMax = 64 };

static void
pitrexstage(char *what)
{
	if(p9_hooks.stage)
		p9_hooks.stage("JOIN", what);
}

void
p9_wifi_join(Ether *edev, char *ssid, uchar *pass, int passlen, int wsec, int wpaauth)
{
	Ctlr *ctl;
	uchar pmk[4 + PmkMax];

	ctl = edev->ctlr;
	if(passlen < 0 || passlen > PmkMax)
		error("wifi join: bad passphrase length");
	ctl->scansecs = 0;			/* no scan starts under the join */
	pitrexstage("INFRA");
	wlcmdint(ctl, WlcSetInfra, 1);
	pitrexstage("AUTH");
	wlcmdint(ctl, WlcSetAuth, 0);		/* open system: WPA comes after it */
	pitrexstage("WSEC");
	wlcmdint(ctl, WlcSetWsec, wsec);
	pitrexstage("SUP WPA");
	wlsetint(ctl, "sup_wpa", wpaauth != 0);
	if(wpaauth != 0){
		if(!waserror()){		/* these two only tune it: a refusal is not the end */
			wlsetint(ctl, "sup_wpa2_eapver", -1);
			wlsetint(ctl, "sup_wpa_tmo", 2500);
			poperror();
		}
		pitrexstage("PMK");
		memset(pmk, 0, sizeof pmk);
		put2(pmk, passlen);
		put2(pmk + 2, PmkIsPassphrase);
		memmove(pmk + 4, pass, passlen);
		if(waserror()){
			memset(pmk, 0, sizeof pmk);
			nexterror();
		}
		/* (a refusal is logged with the first 12 bytes of the ANSWER: its header, not this) */
		wlcmd(ctl, 1, WlcSetWsecPmk, pmk, sizeof pmk, nil, 0);
		poperror();
		memset(pmk, 0, sizeof pmk);
	}
	pitrexstage("WPA AUTH");
	wlcmdint(ctl, WlcSetWpaAuth, wpaauth);
	strncpy(ctl->essid, ssid, sizeof(ctl->essid) - 1);
	ctl->essid[sizeof(ctl->essid) - 1] = '\0';
	pitrexstage("ASSOCIATE");
	wljoin(ctl, ctl->essid, 0, nil);
	pitrexstage("ASSOCIATED");
}

/* The same network again, after it was lost. Everything p9_wifi_join set is still in the
 * chip, the passphrase included (it is nowhere else by now): only the association is asked
 * for again. */
void
p9_wifi_rejoin(Ether *edev)
{
	Ctlr *ctl;

	ctl = edev->ctlr;
	pitrexstage("ASSOCIATE AGAIN");
	wljoin(ctl, ctl->essid, 0, nil);
}
