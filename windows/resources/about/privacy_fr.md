# Confidentialité

Dusktune est un lecteur de musique qui fonctionne sur votre ordinateur. Il n'a ni compte, ni publicité, ni statistiques d'usage, ni pistage.

## Ce que l'application lit

Les dossiers de musique que vous ajoutez, et les fichiers que vous ouvrez. La caméra, uniquement pendant que vous scannez un code d'association pour la synchronisation ; aucune image n'est conservée.

## Ce qui reste sur votre ordinateur

Vos paramètres, listes de lecture et listes intelligentes, file d'attente, nombres d'écoutes et coups de cœur, cache de la bibliothèque, analyse de tonalité/BPM, genres détectés, choix de fonds d'écran vidéo et du visualiseur et journal des avertissements, dans `%APPDATA%\Dusktune`, ainsi que le cache des paroles dans votre dossier de fichiers temporaires. Votre clé API Musixmatch est chiffrée par Windows : seul votre compte Windows peut la lire.

Si vous associez un téléphone pour la synchronisation : son nom, la clé qui permet de le reconnaître, les morceaux identiques sur les deux appareils et ceux pour lesquels vous ne voulez plus être consulté sont conservés dans le même dossier. La clé de synchronisation de cet ordinateur est chiffrée par Windows. Oublier ce téléphone, sur la page Synchronisation, supprime l'association.

La désinstallation de Dusktune conserve ce dossier, pour qu'une réinstallation garde votre bibliothèque et vos listes de lecture. Supprimez le dossier pour tout effacer.

## Ce qui quitte votre ordinateur, et seulement si nécessaire

**LRCLIB** (lrclib.net) : pour trouver les paroles, le titre et l'artiste du morceau.

**Musixmatch** : le titre et l'artiste du morceau, et votre clé API. Seulement si vous avez ajouté une clé.

**MusicBrainz** (musicbrainz.org) : le titre et l'artiste du morceau, quand vous utilisez Baliser > MusicBrainz ou Remplir depuis Internet.

**GitHub** (api.github.com) : une requête pour la liste des versions de Dusktune, afin de vous signaler les mises à jour. Seulement quand vous cliquez sur Version dans les Paramètres, ou si vous activez Rechercher les mises à jour automatiquement (désactivé tant que vous ne l'activez pas).

**YouTube et les autres sites que vous utilisez avec Télécharger depuis un lien** : les mots que vous recherchez ou le lien que vous collez, puis le téléchargement lui-même. L'extrait d'un résultat de recherche est diffusé depuis YouTube (son image et un peu de son). L'outil gratuit qui s'en charge, yt-dlp, vient de GitHub, et y cherche une version plus récente une fois par jour quand vous utilisez Télécharger depuis un lien.

**Discord** : si vous activez Rich Presence, le titre, l'artiste et la durée de lecture du morceau sont transmis à l'application Discord de votre ordinateur, qui les affiche sur votre profil Discord.

**Synchronisation avec votre téléphone**, seulement après avoir associé les deux : les noms, artistes, albums, durées et tailles de vos morceaux, vos coups de cœur, vos listes de lecture, les morceaux que vous copiez, et ce qui est en cours de lecture avec sa pochette sont envoyés directement à Dusktune sur votre téléphone par votre propre réseau local, chiffrés. Il envoie les mêmes informations en retour. Rien ne passe par Internet et aucun serveur n'intervient. Tant que la synchronisation est activée, les autres appareils du même réseau peuvent voir le nom de cet ordinateur et que Dusktune y est ouvert.

La détection des genres se fait entièrement sur votre ordinateur. Rien n'est envoyé en ligne.

Ces services voient l'adresse IP de votre ordinateur, comme tout site web que vous visitez. Leurs propres politiques de confidentialité s'appliquent.

## Signaler un problème

Signaler un problème ouvre un e-mail dans votre application de messagerie, avec la version de l'application, la version de Windows et la langue déjà remplies. Rien n'est envoyé tant que vous ne l'envoyez pas vous-même.

## Vos fichiers

L'application ne modifie les balises ou la pochette d'un morceau que lorsque vous enregistrez, et ne place un fichier dans la Corbeille qu'après votre confirmation. La synchronisation ajoute des morceaux au dossier {sync folder} de votre dossier Musique ; elle n'en supprime ni n'en remplace aucun. Aux listes de lecture et aux coups de cœur, elle ne fait qu'ajouter.

## Contact

[workacckwanrong@gmail.com](mailto:workacckwanrong@gmail.com)
