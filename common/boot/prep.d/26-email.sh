# The stock Email app with Gmail allowed (common/apps/email, docs/apps.md "Email and Gmail"): the patched and re-signed
# copy staged on /data by stage-email.sh is bound over the donor's /system/app/AppEmail before HarmonyOS starts, the
# same way and for the same reasons as Celia Keyboard's (25-celia.sh). A workaround on a closed app (gaps.md J11): only
# over the donor HAPs it was made from (email/donor.sha256); any other donor HAP, a missing stage or
# /data/asteroids/no-email leaves the donor's in place.
E=/data/asteroids/email
H=$R/system/app/AppEmail
if [ -f /data/asteroids/no-email ]; then
    log "email: /data/asteroids/no-email, donor HAPs left in place"
elif [ ! -f $E/AppEmail/AppEmail.hap ] || [ ! -f $E/AppEmail/ExchangeService.hap ] || [ ! -f $E/donor.sha256 ]; then
    log "email: nothing staged, donor HAPs left in place"
elif [ "$(cd $H && sha256sum AppEmail.hap ExchangeService.hap)" != "$(cat $E/donor.sha256)" ]; then
    log "email: the donor HAPs are not the ones the staged patch was made from: not bound (restage with stage-email.sh)"
elif mount --bind $E/AppEmail $H; then
    log "email: patched HAPs bound over /system/app/AppEmail"
else
    log "email: bind failed, donor HAPs left in place"
fi
