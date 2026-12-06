package com.somnia.app.ui.screens

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.somnia.app.data.SoundEventEntity
import com.somnia.app.ui.SomniaViewModel
import com.somnia.app.ui.components.PoliceLogo
import com.somnia.app.ui.components.ScreenHeader
import com.somnia.app.ui.theme.TextSoft

/** Onglet « Favoris » : tous les sons gardés avec un cœur, toutes nuits confondues. */
@Composable
fun FavoritesScreen(vm: SomniaViewModel, openNight: (Long) -> Unit) {
    val favs by remember { vm.dao.favorites() }.collectAsState(initial = emptyList<SoundEventEntity>())
    LazyColumn(Modifier.padding(horizontal = 20.dp)) {
        item { ScreenHeader("Favoris", "${favs.size} son(s) gardé(s) avec un cœur") }
        if (favs.isEmpty()) item {
            Column(Modifier.padding(top = 48.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                PoliceLogo(96.dp, awake = true)
                Spacer(Modifier.height(16.dp))
                Text(
                    "Aucun son en favori.\nTouchez le cœur d'un son dans le rapport d'une nuit pour le retrouver ici.",
                    color = TextSoft, textAlign = TextAlign.Center,
                )
            }
        }
        items(favs, key = { it.id }) { e ->
            EventCard(e, vm, showDate = true, onOpenNight = { openNight(e.sessionId) })
        }
        item { Spacer(Modifier.height(16.dp)) }
    }
}
