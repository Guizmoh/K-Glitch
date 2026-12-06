package com.somnia.app.ui

import android.app.Application
import android.content.Context
import android.content.Intent
import androidx.core.content.FileProvider
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.somnia.app.alarm.AlarmScheduler
import com.somnia.app.data.Settings
import com.somnia.app.data.SettingsRepository
import com.somnia.app.data.SleepSession
import com.somnia.app.data.SomniaDatabase
import com.somnia.app.data.SoundEventEntity
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File

class SomniaViewModel(app: Application) : AndroidViewModel(app) {
    val dao = SomniaDatabase.get(app).dao()
    private val settingsRepo = SettingsRepository.get(app)
    val settings: StateFlow<Settings> = settingsRepo.settings
    val sessions: StateFlow<List<SleepSession>> =
        dao.sessions().stateIn(viewModelScope, SharingStarted.Eagerly, emptyList())

    /** Étiquettes du journal choisies avant de lancer la nuit. */
    var pendingTags: Set<String> = emptySet()

    fun updateSettings(t: (Settings) -> Settings) {
        settingsRepo.update(t)
        AlarmScheduler.scheduleBedtime(getApplication(), settingsRepo.settings.value)
    }

    fun saveSession(s: SleepSession) = viewModelScope.launch { dao.updateSession(s) }

    fun applyPendingTags(sessionId: Long) = viewModelScope.launch {
        if (pendingTags.isEmpty()) return@launch
        dao.session(sessionId)?.let { if (it.tags.isEmpty()) dao.updateSession(it.copy(tags = pendingTags.joinToString(","))) }
    }

    /** Corrige le type d'un son et ajuste la sensibilité ; renvoie le message à afficher. */
    fun correctEvent(e: SoundEventEntity, right: com.somnia.app.audio.SoundType): String? {
        val wrong = com.somnia.app.audio.SoundType.fromName(e.type)
        viewModelScope.launch { dao.updateEvent(e.copy(type = right.name, userCorrected = true)) }
        var msg: String? = null
        settingsRepo.update { st -> com.somnia.app.analysis.Feedback.adjust(st, wrong, right).also { msg = it.second }.first }
        return msg
    }

    fun toggleNightFavorite(s: SleepSession) = viewModelScope.launch { dao.updateSession(s.copy(favorite = !s.favorite)) }

    /** Renomme un son (nom vide = nom d'origine). */
    fun renameEvent(e: SoundEventEntity, name: String) = viewModelScope.launch {
        dao.updateEvent(e.copy(name = name.trim().take(60).ifEmpty { null }))
    }

    fun toggleFavorite(e: SoundEventEntity) = viewModelScope.launch { dao.updateEvent(e.copy(favorite = !e.favorite)) }

    fun deleteEvent(e: SoundEventEntity) = viewModelScope.launch {
        AudioPlayer.stop()
        e.audioPath?.let { File(it).delete() }
        e.enhancedPath?.let { File(it).delete() }
        dao.deleteEvent(e)
    }

    fun deleteSession(s: SleepSession) = viewModelScope.launch {
        AudioPlayer.stop()
        File(getApplication<Application>().filesDir, "recordings/${s.id}").deleteRecursively()
        dao.deleteSession(s)
    }

    /**
     * Partage un son (mail, WhatsApp, MMS…). Le fichier est copié avec un nom lisible,
     * avec un petit texte (type, heure, durée).
     */
    fun shareAudio(context: Context, e: SoundEventEntity, path: String, enhanced: Boolean) {
        val type = com.somnia.app.audio.SoundType.fromName(e.type)
        val base = e.name?.let { safeName(it) } ?: type.label.substringBefore(' ').replace("/", "")
        val name = "Police-du-Dodo_${base}_${Fmt.time(e.timestamp).replace(":", "h")}" +
            (if (enhanced) "_voix-claire" else "") + ".wav"
        val dir = File(context.cacheDir, "exports").apply { mkdirs() }
        val copy = File(dir, name).also { File(path).copyTo(it, overwrite = true) }
        val uri = FileProvider.getUriForFile(context, "${context.packageName}.files", copy)
        val text = buildString {
            append("${e.name ?: type.label} – ${Fmt.day(e.timestamp)} à ${Fmt.time(e.timestamp)} (${Fmt.seconds(e.durationMs)}) – Police du Dodo")
        }
        val send = Intent(Intent.ACTION_SEND).setType("audio/wav")
            .putExtra(Intent.EXTRA_STREAM, uri).putExtra(Intent.EXTRA_TEXT, text).putExtra(Intent.EXTRA_SUBJECT, "Enregistrement de la nuit")
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        send.clipData = android.content.ClipData.newRawUri(name, uri)
        context.startActivity(Intent.createChooser(send, "Partager par mail, WhatsApp, MMS…").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    }

    /** Partage plusieurs sons d'un coup (mail, WhatsApp…), avec la liste et les textes. */
    fun shareMany(context: Context, events: List<SoundEventEntity>) {
        val dir = File(context.cacheDir, "exports").apply { mkdirs() }
        val uris = ArrayList<android.net.Uri>()
        val text = StringBuilder("Enregistrements de la nuit – Police du Dodo\n")
        events.sortedBy { it.timestamp }.forEachIndexed { i, e ->
            val path = e.enhancedPath ?: e.audioPath ?: return@forEachIndexed
            val type = com.somnia.app.audio.SoundType.fromName(e.type)
            val copy = File(dir, "%02d_%s_%s.wav".format(i + 1, e.name?.let { safeName(it) } ?: type.label.substringBefore(' ').replace("/", ""), Fmt.time(e.timestamp).replace(":", "h")))
            File(path).copyTo(copy, overwrite = true)
            uris += FileProvider.getUriForFile(context, "${context.packageName}.files", copy)
            text.append("\n${i + 1}. ${e.name ?: type.label} – ${Fmt.shortDay(e.timestamp)} à ${Fmt.time(e.timestamp)} (${Fmt.seconds(e.durationMs)})")
        }
        if (uris.isEmpty()) return
        val send = Intent(Intent.ACTION_SEND_MULTIPLE).setType("audio/wav")
            .putParcelableArrayListExtra(Intent.EXTRA_STREAM, uris).putExtra(Intent.EXTRA_TEXT, text.toString())
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        send.clipData = android.content.ClipData.newRawUri("", uris[0]).apply { uris.drop(1).forEach { addItem(android.content.ClipData.Item(it)) } }
        context.startActivity(Intent.createChooser(send, "Partager ${uris.size} son(s)").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    }

    /** Met en favoris (ou retire si tous le sont déjà). */
    fun favoriteMany(events: List<SoundEventEntity>) = viewModelScope.launch {
        val fav = !events.all { it.favorite }
        events.forEach { dao.updateEvent(it.copy(favorite = fav)) }
    }

    fun deleteMany(events: List<SoundEventEntity>) = viewModelScope.launch {
        AudioPlayer.stop()
        events.forEach { e ->
            e.audioPath?.let { File(it).delete() }; e.enhancedPath?.let { File(it).delete() }
            dao.deleteEvent(e)
        }
    }

    /** Export CSV de toutes les nuits et de tous les événements. */
    fun exportCsv(context: Context) = viewModelScope.launch {
        val file = withContext(Dispatchers.IO) {
            val dir = File(context.cacheDir, "exports").apply { mkdirs() }
            val f = File(dir, "police_du_dodo_export.csv")
            val sessions = dao.finishedSessions()
            val events = dao.allEvents().groupBy { it.sessionId }
            f.bufferedWriter().use { w ->
                w.appendLine("nuit_debut;nuit_fin;score;profond_min;leger_min;eveil_min;reveils;ronflement_min;humeur;etiquettes;evenement_heure;evenement_type;duree_s;confiance;pic_db")
                for (s in sessions) {
                    val base = listOf(
                        Fmt.day(s.startTime) + " " + Fmt.time(s.startTime), s.endTime?.let { Fmt.time(it) } ?: "",
                        s.score?.toString() ?: "", s.deepMinutes, s.lightMinutes, s.awakeMinutes, s.awakenings,
                        s.snoringMinutes, s.morningMood, s.tags,
                    ).joinToString(";")
                    val evs = events[s.id].orEmpty()
                    if (evs.isEmpty()) w.appendLine("$base;;;;;")
                    for (e in evs) {
                        w.appendLine("$base;${Fmt.timeSec(e.timestamp)};${e.type};${e.durationMs / 1000};${"%.2f".format(e.confidence)};${"%.1f".format(e.peakDb)}")
                    }
                }
            }
            f
        }
        val uri = FileProvider.getUriForFile(context, "${context.packageName}.files", file)
        context.startActivity(
            Intent.createChooser(
                Intent(Intent.ACTION_SEND).setType("text/csv").putExtra(Intent.EXTRA_STREAM, uri)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION),
                "Exporter mes nuits",
            ),
        )
    }

    /** Nom de fichier sans caractères gênants. */
    private fun safeName(n: String) = n.trim().replace(Regex("[^\\p{L}\\p{N} _-]"), "").replace(' ', '-').take(40).ifEmpty { "son" }
}
