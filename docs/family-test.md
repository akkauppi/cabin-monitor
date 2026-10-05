# Perheen kokeilu

Verkkonäkymä ja S3:n näyttö ovat suomeksi. Anturien nimet voivat sisältää ä-, ö-
ja å-kirjaimia. Nykyiset omistajan antamat nimet säilyvät.

## Katselulinkki

Omistajan kirjautuneessa näkymässä kohdassa **Perheen katselulinkki** on valinta
**Salli katselu ilman kirjautumista**. Kun se on käytössä, **Kopioi linkki** antaa
perheelle jaettavan osoitteen. Siitä näkee mittaukset ja historian ilman
kirjautumista. Kaikki osoitteen tietävät voivat lukea tiedot. Osoite ei anna
oikeutta asetuksiin tai anturihakuun.

Poista valinta, kun haluat sulkea linkin. Se estää seuraavat sivu- ja tietopyynnöt.
Jo katsottuja tietoja tai kuvakaappauksia ei voi poistaa vastaanottajalta.
Omistajan kirjautunut näkymä toimii myös linkin ollessa suljettu.

Tämän asennuksen Cloudflare Access -sovelluksen ja omistajan kirjautumiskäytännön
istunto on 720 tuntia eli 30 päivää. Muutos koskee uusia kirjautumisistuntoja.
Cloudflaren tavallisen selainistunnon enimmäispituus on yksi kuukausi;
selaintietojen poistaminen tai yksityinen selaus voi aiheuttaa aiemman
uudelleenkirjautumisen. [Cloudflaren istunto-ohje](https://developers.cloudflare.com/cloudflare-one/access-controls/access-settings/session-management/)

## Historia

Perheen alkunäkymä näyttää anturien nimet, lämpötilat, kosteudet ja mittauksen
iän. Paina mittauksen ikää, kun haluat tarkan ajan ja lisätiedot. **Tuore**-merkkiä
ei toisteta jokaisessa kortissa; odotus-, vanhentumis- ja kellovaroitukset näkyvät
edelleen heti. Yläreunan **Valikko** sisältää asennuksen ja mittausten tulkintaohjeen.

Valitse **Historia**-kohdassa vertailtavat anturit ja joko **Lämpötila** tai
**Kosteus**. Aluksi kaikki anturit näkyvät yhdessä. Valinnat muistetaan tässä
selaimessa. Antureilla on eri värit ja viivatyylit sekä yhteinen aika- ja
arvoasteikko. Lämpötilakuvaajassa näkyy myös 0 °C:n viiteviiva.
Ajanjaksot ovat 1 h, 6 h, 24 h, 7 vrk, 30 vrk ja **Vuosi**. **Edellinen** ja **Seuraava**
siirtävät tarkasteltavaa ajanjaksoa. **Nyt** palaa nykyhetkeen. Perheen näkymässä
**Arvot ja ääriarvot** avaa tarkat vertailuarvot ja **Selaa mittauksia**
-liukusäätimen. Myös kuvaajan koskettaminen avaa arvot. Liukusäädin toimii
nuolinäppäimillä. **Kuvaajan ohje** avaa selitykset ja tiedon tarkkuudesta.
Kaikki alla näkyvät arvot koskevat samaa mittausjaksoa. Puuttuva arvo merkitään
**Ei mittausta**, eikä sitä korvata toisen ajankohdan arvolla. Kunkin anturin
koko valitun ajanjakson alin ja ylin arvo näkyvät myös.

Nykyhetken kuvaaja päivittyy uusien mittausten mukana ilman sivun lataamista
uudelleen. Aiemman ajanjakson selaaminen pitää näkymän paikallaan; **Nyt**
palauttaa automaattisen seurannan. Tarkassa kuvaajassa piste sijoitetaan
tallennetun havainnon aikaan. Saman keruujakson anturit näkyvät samassa
tarkastelussa, vaikka viimeiset radioviestit osuisivat viiden minuutin rajan
eri puolille. Viiva päättyy viimeisimpään saapuneeseen havaintoon. Oikeaan
reunaan voi jäädä tilaa seuraavaa, yleensä viiden minuutin välein tulevaa
lähetystä odottaessa; viivaa ei jatketa keksityillä mittauksilla.

Viiva on näytemäärillä painotettu keskiarvo. **30 vrk**- ja vuosinäkymissä
vaalea varjostus näyttää kunkin vuorokauden pienimmän ja suurimman arvon.
Varjostus kuvaa havaittua vaihtelua. Kuluva päivä näkyy vaaleampana ja merkinnällä
**tänään kesken**. Kosketa päivää ja valitse **Näytä päivän mittaukset**, kun
haluat tarkastella sen säilytettyjä mittauksia lähempää.

Tarkkuus on enintään vuorokauden näkymässä viisi minuuttia. Viikkonäkymä käyttää
leveällä näytöllä puolen tunnin jaksoja ja kapealla näytöllä vuorokausia.
Kuukausi- ja vuosinäkymät käyttävät vuorokausia. Lyhyissä näkymissä vaaleat
pystyviivat näyttävät jakson pienimmän ja suurimman arvon. Päivämäärien ja
pisteiden määrää vähennetään, kun näyttö on kapea. Poistettu tarkka historia
näkyy säilytettyinä tunti- tai vuorokausiyhteenvetoina. Tunti- ja vuorokausiyhteenvedot tallennetaan pysyvästi:
ne säilyttävät näytemäärät, summat sekä mitatut minimit ja maksimit. Vuorokausi
vaihtuu mökin aikavyöhykkeen keskiyöllä; kesäaikapäivät voivat olla 23 tai 25
tuntia. Kuluva tunti tai päivä täydentyy uusilla mittauksilla. Näytteettömiä
jaksoja ei täytetä keksityillä arvoilla. Tuntemattoman kellon mittauksia ei
sijoiteta aikajanalle. Historia alkaa anturin lisäämisestä; aikaisempia
mittauksia ei voida palauttaa jälkikäteen.

Ajat näkyvät mökin aikavyöhykkeellä. Ajan yhteydessä näkyvä **UTC+3** tarkoittaa
kesäaikaa ja **UTC+2** normaaliaikaa. Syksyn kellonsiirrossa sama kellonaika
esiintyy kahdesti, mutta kuvaajan pisteet ja tuntitiedot pysyvät erillisinä.
Kyseinen vuorokausi sisältää 25 tuntia ja kevään siirtymäpäivä 23 tuntia.

## Mittausten tuoreus

Verkkonäkymä käyttää palvelimen aikaa ja näyttää mittauksen todellisen iän.
Viiden minuutin lähetysvälillä **Tuore** kattaa enintään seitsemän minuuttia,
**Odottaa päivitystä** seitsemästä yhteentoista minuuttiin ja **Vanhentunut**
yli yksitoista minuuttia. Näin lähetysviive ja selaimen minuutin päivitysväli
eivät heti aiheuta vanhentumisvaroitusta. Laitteen paikallinen viiden minuutin
raja säilyy, koska sillä on pääsy suoriin BLE-mittauksiin.

Ohjelmistoversiossa 0.4.4 S3 lähettää valmiin mittausjakson heti, kun se on
tallennettu lähetysjonoon ja yhteys toimii. Näin lähetysajastin ei vähitellen
jää jälkeen mittausjaksoista. Tavallinen keruuväli on edelleen viisi minuuttia,
ja selain tarkistaa uudet tiedot minuutin välein. Todellinen yhteyskatko tai
lähetyksen uudelleenyritys voi yhä aiheuttaa odotustilan.

## Aloitusnäytön kuvake ja tallennustila

**Lisää aloitusnäyttöön** (perheen näkymässä **Valikko**-kohdassa, omistajalla
yläreunassa) avaa selaimen asennuspyynnön, kun selain
tukee sitä. Muussa tapauksessa painike näyttää ohjeet: Androidissa selaimen
valikko → Lisää aloitusnäyttöön, iPhonessa Safari → Jaa → Lisää Koti-valikkoon.
Kuvake avaa saman katselulinkin. Mittausten lataaminen tarvitsee verkkoyhteyden.
Asennus ei muuta linkin käyttöoikeuksia. Katselulinkin otsikko ei paljasta mökin
nimeä, ja usean anturin vertailu toimii siinä samoin kuin omistajan näkymässä.

Omistajan **Historia ja tallennustila** näyttää säilytysajat: 30 vrk tarkkoja
jaksoja normaalilla viiden minuutin välillä, vähintään 5 vuotta tuntitietoja ja
10 vuotta päivätietoja. Yhden minuutin välillä tarkat jaksot säilyvät 7 vrk.
Vanhan ajankohdan tarkentaminen näyttää jäljellä olevan tunti- tai päivätason.

**Vapauta tallennustilaa** näyttää poistettavien tarkkojen jaksojen määrän.
Valitse säilytettävä aika, tarkista esikatselu ja paina **Vapauta tilaa →
Vahvista siivous**. Tunti- ja päivätiedot sekä anturien viimeisimmät arvot
säilyvät. **Peruuta** ei poista mitään. Suuri siivous jatkuu automaattisesti
pienissä erissä, vaikka sivun sulkee. **Päivitä tilanne** näyttää etenemisen.

## S3:n näyttö

Lyhyt **KEY**-painallus vaihtaa seuraavaan näkymään:

1. Kunkin anturin lämpötila suurena, muiden anturien arvot alhaalla.
2. Kaikkien anturien lämpötilat.
3. Kaikkien anturien kosteudet.
4. Laitteen tila.

Viiden sekunnin painallus avaa Wi-Fi-asetukset. Se ei ole BOOT- tai PWR-painike.
Suuri lämpötila käyttää tavallisesti 70 pikselin korkuisia numeroita. Puuttuva
arvo näkyy viivoina, vanhentunut mittaus ja varoitus merkitään erikseen.

## Laitteen tila ja ilmoitukset

Omistajan **Laitteen tila ja ilmoitukset** näyttää sillan yhteyden, ohjelmiston,
käynnissäoloajan, kellon, anturikuuntelun, tallennuksen ja lähetysjonon. Tilatieto
saapuu yleensä kerran minuutissa. Näkymässä näkyvät myös häiriöiden ja palautumisten
historia sekä päivityksen tila. Perheen katselulinkki ei näytä näitä omistajan toimintoja.

Oletuksena sillan puuttumisesta ilmoitetaan 15 minuutin ja anturin mittausten
puuttumisesta 20 minuutin jälkeen. Omistaja voi muuttaa rajoja. Tarkistus tehdään
tässä asennuksessa viiden minuutin välein, joten ilmoitus voi tulla rajaa myöhemmin.
Ilmoitukset näkyvät vain tässä näkymässä: sähköpostia tai puhelimen ilmoitusta ei lähetetä.

Etäpäivitys valitaan **Päivitä ohjelmisto** -toiminnolla ja vahvistetaan erikseen.
Päivitys käynnistää laitteen uudelleen. Alkanutta pitkäaikaistestiä seurataan
[koemuistion](unattended-test.md) mukaan; päivitys tehdään sovitun huoltotarpeen yhteydessä.

## Deployment notes

Apply migrations through `0007_operations.sql`. `tools/configure-cloud.mjs`
accepts `--family-hostname` and `--family-name`; this adds a separate read-only
Worker configuration and `FAMILY_ORIGIN` to the owner dashboard. Deploy all three
Workers. Keep the owner Worker under Access; the family Worker uses the D1
switch, defaults disabled and must run its Worker before serving assets.
It deliberately has no configuration, discovery or ingestion handler.

The family switch is site-scoped, administrator-only and protected by the
existing Origin and mutation-intent checks. Responses are private/no-store and
marked noindex. The public title is generic; the private site name/ID, tokens, hardware identifiers
and gateway diagnostics are omitted from family current readings. The family hostname alone is not a secret.

History queries enforce a site-owned enabled sensor, integer dates and a maximum
366-day range, use indexed sensor/time ranges and return at most 746 points.
Up to seven days uses retained observations; longer ranges use stored hourly
or daily summaries. See [summary storage and backfill](history-storage.md).
Automatic retention keeps 30 days of five-minute detail (7 days at one minute),
five years of hourly summaries and ten years of daily summaries. Old short-range
requests use retained summaries. Only the owner can preview/confirm cleanup.
CSV export, archived-sensor browsing and external notification delivery remain separate work; owner dashboard health alerts are implemented.
