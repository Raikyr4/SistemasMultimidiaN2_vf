#include <gst/gst.h>
#include <stdlib.h>

static void ao_criar_pad(GstElement *origem, GstPad *pad, gpointer dados)
{
    GstElement *fila = GST_ELEMENT(dados);
    GstPad *entrada = gst_element_get_static_pad(fila, "sink");
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) caps = gst_pad_query_caps(pad, NULL);

    if (!gst_pad_is_linked(entrada) && !gst_caps_is_empty(caps))
    {
        const gchar *tipo = gst_structure_get_name(gst_caps_get_structure(caps, 0));
        if (g_str_has_prefix(tipo, "video/x-raw"))
        {
            if (gst_pad_link(pad, entrada) == GST_PAD_LINK_OK)
                g_print("Fonte de video conectada.\n");
            else
                g_printerr("Falha ao conectar o video da fonte.\n");
        }
    }
    gst_caps_unref(caps);
    gst_object_unref(entrada);
    (void)origem;
}

int main(int argc, char *argv[])
{
    gst_init(&argc, &argv);
    if (argc < 3)
    {
        g_printerr("Uso: %s VIDEO IP_DESTINO [PORTA] [LARGURA] [ALTURA] [FPS] [BITRATE_KBPS]\n", argv[0]);
        return 1;
    }

    const gchar *destino = argv[2];
    int porta = argc > 3 ? atoi(argv[3]) : 5000;
    int largura = argc > 4 ? atoi(argv[4]) : 640;
    int altura = argc > 5 ? atoi(argv[5]) : 360;
    int fps = argc > 6 ? atoi(argv[6]) : 25;
    int bitrate = argc > 7 ? atoi(argv[7]) : 500;
    if (!g_hostname_is_ip_address(destino) || porta < 1 || porta > 65535 ||
        largura < 16 || altura < 16 || largura % 2 || altura % 2 ||
        fps < 1 || fps > 120 || bitrate < 50)
    {
        g_printerr("Parametros invalidos: IP, porta 1-65535, resolucao par, FPS 1-120, bitrate >= 50.\n");
        return 1;
    }

    GError *erro = NULL;
    gchar *uri = gst_filename_to_uri(argv[1], &erro);
    if (!uri)
    {
        g_printerr("Caminho do video invalido: %s\n", erro ? erro->message : "?");
        g_clear_error(&erro);
        return 1;
    }

    gchar *descricao = g_strdup_printf(
        "uridecodebin name=fonte uri=\"%s\" "
        "queue name=entrada ! videoconvert ! tee name=divisor "
        "divisor. ! queue ! videoconvert ! autovideosink sync=true "
        "divisor. ! queue ! videoscale ! videorate "
        "! video/x-raw,width=%d,height=%d,framerate=%d/1 "
        "! videoconvert ! x264enc bitrate=%d speed-preset=ultrafast tune=zerolatency key-int-max=%d "
        "! h264parse config-interval=-1 ! mpegtsmux alignment=7 "
        "! udpsink host=%s port=%d sync=false",
        uri, largura, altura, fps, bitrate, fps, destino, porta);
    g_free(uri);

    GstElement *pipeline = gst_parse_launch(descricao, &erro);
    g_free(descricao);
    if (erro || !pipeline)
    {
        g_printerr("Erro ao montar pipeline (plugins GStreamer): %s\n", erro ? erro->message : "desconhecido");
        g_clear_error(&erro);
        if (pipeline) gst_object_unref(pipeline);
        return 1;
    }
    GstElement *fonte = gst_bin_get_by_name(GST_BIN(pipeline), "fonte");
    GstElement *entrada = gst_bin_get_by_name(GST_BIN(pipeline), "entrada");
    g_signal_connect(fonte, "pad-added", G_CALLBACK(ao_criar_pad), entrada);
    gst_object_unref(fonte);
    gst_object_unref(entrada);

    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
        g_printerr("Falha ao iniciar transmissor.\n");
        gst_object_unref(pipeline);
        return 1;
    }
    g_print("Reproduzindo localmente e transmitindo para %s:%d (%dx%d, %d FPS, %d kbps).\n",
            destino, porta, largura, altura, fps, bitrate);

    GstBus *bus = gst_element_get_bus(pipeline);
    GstMessage *msg = gst_bus_timed_pop_filtered(bus, GST_CLOCK_TIME_NONE,
        (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
    int resultado = 0;
    if (msg && GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR)
    {
        GError *falha = NULL;
        gst_message_parse_error(msg, &falha, NULL);
        g_printerr("Erro em %s: %s\n", GST_OBJECT_NAME(msg->src), falha->message);
        g_clear_error(&falha);
        resultado = 1;
    }
    else if (msg)
        g_print("Video terminou (EOS).\n");
    if (msg) gst_message_unref(msg);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
    return resultado;
}
