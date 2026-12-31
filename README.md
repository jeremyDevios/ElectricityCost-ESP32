# ElectricityCost-ESP32

Un petit écran qui affiche en direct le coût de votre électricité, à partir des données de Home Assistant. Il tourne sur une carte Waveshare ESP32-C6-LCD-1.47 avec [ESPHome](https://esphome.io).

<table>
  <tr>
    <td align="center"><img src="Prototype/demarrage.gif" width="230" alt="Au démarrage, un reflet parcourt la jauge, puis les montants défilent et la courbe se trace"></td>
    <td align="center"><img src="Prototype/paliers.gif" width="230" alt="Le coût du jour monte et la jauge passe du bleu au vert, à l'orange puis au rouge"></td>
    <td align="center"><img src="Prototype/minuit.gif" width="230" alt="À minuit, le coût du jour repart de zéro et la courbe se décale d'un jour"></td>
  </tr>
  <tr>
    <td align="center"><b>Démarrage</b></td>
    <td align="center"><b>Le coût du jour augmente</b></td>
    <td align="center"><b>Passage à minuit</b></td>
  </tr>
</table>

_Images issues d'une simulation du code d'affichage, avec des montants d'exemple._

## Ce qu'affiche l'écran

- **Le coût du jour**, entouré d'une jauge pleine à 7 €
- **Le total du mois**
- **La courbe des 4 derniers jours**, avec un point qui pulse sur la journée en cours

La jauge et la LED de la carte suivent les mêmes paliers :

| Coût du jour | Couleur |
| --- | --- |
| Jusqu'à 1 € | 🔵 Bleu |
| De 1 à 3 € | 🟢 Vert |
| De 3 à 5 € | 🟠 Orange |
| Au-delà de 5 € | 🔴 Rouge |

Si le prix est indisponible, l'écran affiche `--,--` et la LED devient blanche.

## Ce qu'il faut

- Une carte Waveshare ESP32-C6-LCD-1.47
- ESPHome 2026.12
- Home Assistant, avec deux capteurs : `sensor.prix_journalier_total` et `sensor.prix_mois_total`

## Installation

1. Copiez `electricityCostEspHome.yml` et le dossier `common/` au même endroit.
2. À côté, créez un fichier `secrets.yaml` avec votre Wi-Fi :

   ```yaml
   wifi_ssid: "Nom du réseau"
   wifi_password: "Mot de passe"
   ```

3. Dans Home Assistant, ajoutez l'historique des jours précédents avec [`home_assistant_config.yaml`](home_assistant_config.yaml).
4. Branchez la carte en USB et installez le firmware :

   ```bash
   esphome run electricityCostEspHome.yml
   ```

Le [guide détaillé](README_INTERFACE.md) explique chaque étape, la personnalisation (textes, couleurs, paliers, animations) et le dépannage.

## Contenu du dépôt

| Fichier | Rôle |
| --- | --- |
| `electricityCostEspHome.yml` | Configuration ESPHome : carte, capteurs, LED, écran |
| `common/cost_ui.h` | Dessin et animations de l'interface |
| `common/*.otf` | Polices |
| `home_assistant_config.yaml` | Historique des jours précédents, à ajouter à Home Assistant |
| `README_INTERFACE.md` | Guide d'installation et de personnalisation |

## Licence

[MIT](LICENSE)
