#include <gst/gst.h>
#include <signal.h>
#include <stdlib.h>

static volatile sig_atomic_t parar = 0;
static void ao_interromper(int sinal) { (void)sinal; parar = 1; }

static void ao_criar_pad(GstElement *demux, GstPad *pad, gpointer dados)
{
    GstElement *fila = GST_ELEMENT(dados);
    GstPad *entrada = gst_element_get_static_pad(fila, "sink");
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) caps = gst_pad_query_caps(pad, NULL);
    if (!gst_pad_is_linked(entrada) && !gst_caps_is_empty(caps))
    {
        const gchar *tipo = gst_structure_get_name(gst_caps_get_structure(caps, 0));
        if (g_str_has_prefix(tipo, "video/x-h264"))
        {
            if (gst_pad_link(pad, entrada) != GST_PAD_LINK_OK)
                g_printerr("Falha ao ligar video H.264 do tsdemux.\n");
        }
    }
    gst_caps_unref(caps);
    gst_object_unref(entrada);
    (void)demux;
}

int main(int argc, char *argv[])
{
    gst_init(&argc, &argv);
    int porta = argc > 1 ? atoi(argv[1]) : 5000;
    const gchar *arquivo = argc > 2 ? argv[2] : "gravacoes/recebido.ts";
    guint64 timeout_ms = argc > 3 ? g_ascii_strtoull(argv[3], NULL, 10) : 0;
    if (porta < 1 || porta > 65535 || (argc > 3 && timeout_ms == 0))
    {
        g_printerr("Uso: %s [PORTA 1-65535] [ARQUIVO.ts] [TEMPO_SEM_PACOTES_MS opcional]\n", argv[0]);
        return 1;
    }
    gchar *pasta = g_path_get_dirname(arquivo);
    if (g_mkdir_with_parents(pasta, 0755) != 0)
    {
        g_printerr("Nao foi possivel criar a pasta: %s\n", pasta);
        g_free(pasta);
        return 1;
    }
    g_free(pasta);

    /* Barras normais tambem sao aceitas pelo Windows e evitam escapes no parser. */
    gchar *local_arquivo = g_strdup(arquivo);
    for (gchar *p = local_arquivo; *p; p++)
        if (*p == '\\') *p = '/';
    gchar *timeout_config = timeout_ms > 0
        ? g_strdup_printf("timeout=%" G_GUINT64_FORMAT, timeout_ms * GST_MSECOND)
        : g_strdup("");
    gchar *descricao = g_strdup_printf(
        "udpsrc name=entrada port=%d %s buffer-size=2097152 "
        "caps=\"video/mpegts,systemstream=(boolean)true,packetsize=(int)188\" "
        "! tee name=divisor "
        "divisor. ! queue ! filesink location=\"%s\" sync=false "
        "divisor. ! queue ! tsdemux name=demux latency=200 "
        "queue name=fila ! h264parse ! avdec_h264 ! videoconvert ! autovideosink sync=false",
        porta, timeout_config, local_arquivo);
    g_free(local_arquivo);
    g_free(timeout_config);
    GError *erro = NULL;
    GstElement *pipeline = gst_parse_launch(descricao, &erro);
    g_free(descricao);
    if (erro || !pipeline)
    {
        g_printerr("Erro ao montar pipeline (plugins GStreamer): %s\n", erro ? erro->message : "desconhecido");
        g_clear_error(&erro);
        if (pipeline) gst_object_unref(pipeline);
        return 1;
    }
    GstElement *demux = gst_bin_get_by_name(GST_BIN(pipeline), "demux");
    GstElement *fila = gst_bin_get_by_name(GST_BIN(pipeline), "fila");
    g_signal_connect(demux, "pad-added", G_CALLBACK(ao_criar_pad), fila);
    gst_object_unref(demux);
    gst_object_unref(fila);

    signal(SIGINT, ao_interromper);
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
        g_printerr("Falha ao iniciar receptor (porta %d pode estar ocupada).\n", porta);
        gst_object_unref(pipeline);
        return 1;
    }
    g_print("Recebendo UDP na porta %d; exibindo e gravando em %s\n", porta, arquivo);
    if (timeout_ms > 0)
        g_print("O receptor encerra apos %" G_GUINT64_FORMAT " ms sem pacotes.\n", timeout_ms);
    else
        g_print("Pressione Ctrl+C para finalizar e fechar o arquivo.\n");

    GstBus *bus = gst_element_get_bus(pipeline);
    int resultado = 0;
    while (!parar)
    {
        GstMessage *msg = gst_bus_timed_pop_filtered(bus, 200 * GST_MSECOND,
            (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS | GST_MESSAGE_ELEMENT));
        if (!msg) continue;
        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR)
        {
            GError *falha = NULL;
            gst_message_parse_error(msg, &falha, NULL);
            g_printerr("Erro em %s: %s\n", GST_OBJECT_NAME(msg->src), falha->message);
            g_clear_error(&falha);
            resultado = 1;
        }
        else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS)
            g_print("Fim do fluxo recebido (EOS).\n");
        else
        {
            const GstStructure *estrutura = gst_message_get_structure(msg);
            if (estrutura && gst_structure_has_name(estrutura, "GstUDPSrcTimeout"))
                g_print("Sem pacotes no prazo configurado; finalizando a gravacao.\n");
            else
            {
                gst_message_unref(msg);
                continue;
            }
        }
        gst_message_unref(msg);
        break;
    }
    gst_element_set_state(pipeline, GST_STATE_NULL); /* fecha e descarrega o filesink */
    gst_object_unref(bus);
    gst_object_unref(pipeline);
    g_print("Arquivo salvo: %s\n", arquivo);
    return resultado;
}
