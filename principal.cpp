#include <gst/gst.h>
#include <glib.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>

static volatile sig_atomic_t interromper = 0;

static void ao_interromper(int sinal)
{
    (void)sinal;
    interromper = 1;
}

static void ligar_pad_video(GstElement *origem, GstPad *pad, gpointer dados)
{
    const gchar *caps_video = static_cast<const gchar *>(dados);
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps)
        caps = gst_pad_query_caps(pad, nullptr);
    if (!caps || gst_caps_is_empty(caps))
    {
        if (caps)
            gst_caps_unref(caps);
        return;
    }

    const gchar *tipo = gst_structure_get_name(gst_caps_get_structure(caps, 0));
    if (g_str_has_prefix(tipo, caps_video))
    {
        GstElement *fila = GST_ELEMENT(g_object_get_data(G_OBJECT(origem), "fila-video"));
        GstPad *entrada = gst_element_get_static_pad(fila, "sink");
        if (!gst_pad_is_linked(entrada) && gst_pad_link(pad, entrada) != GST_PAD_LINK_OK)
            g_printerr("Falha ao conectar o pad %s.\n", caps_video);
        gst_object_unref(entrada);
    }
    gst_caps_unref(caps);
}

static GstElement *montar_transmissor(const gchar *uri, gint porta, gint largura,
                                      gint altura, gint fps, gint bitrate)
{
    gchar *descricao = g_strdup_printf(
        "uridecodebin name=fonte "
        "queue name=entrada ! videoconvert ! tee name=divisor "
        "divisor. ! queue ! videoconvert ! autovideosink sync=true "
        "divisor. ! queue ! videoscale ! videorate "
        "! video/x-raw,width=%d,height=%d,framerate=%d/1 "
        "! videoconvert ! x264enc bitrate=%d speed-preset=ultrafast "
        "tune=zerolatency key-int-max=%d "
        "! h264parse config-interval=-1 ! mpegtsmux alignment=7 "
        "! udpsink host=127.0.0.1 port=%d sync=false",
        largura, altura, fps, bitrate, fps, porta);

    GError *erro = nullptr;
    GstElement *pipeline = gst_parse_launch(descricao, &erro);
    g_free(descricao);
    if (erro || !pipeline)
    {
        g_printerr("Erro ao montar transmissor: %s\n", erro ? erro->message : "pipeline vazia");
        g_clear_error(&erro);
        if (pipeline)
            gst_object_unref(pipeline);
        return nullptr;
    }

    GstElement *fonte = gst_bin_get_by_name(GST_BIN(pipeline), "fonte");
    GstElement *fila = gst_bin_get_by_name(GST_BIN(pipeline), "entrada");
    g_object_set(fonte, "uri", uri, nullptr);
    g_object_set_data(G_OBJECT(fonte), "fila-video", fila);
    g_signal_connect(fonte, "pad-added", G_CALLBACK(ligar_pad_video),
                     const_cast<gchar *>("video/x-raw"));
    gst_object_unref(fonte);
    gst_object_unref(fila);
    return pipeline;
}

static GstElement *montar_receptor(gint porta, const gchar *arquivo)
{
    gchar *pasta = g_path_get_dirname(arquivo);
    if (g_mkdir_with_parents(pasta, 0755) != 0)
    {
        g_printerr("Nao foi possivel criar a pasta de gravacao: %s\n", pasta);
        g_free(pasta);
        return nullptr;
    }
    g_free(pasta);

    gchar *descricao = g_strdup_printf(
        "udpsrc name=entrada port=%d buffer-size=2097152 "
        "caps=\"video/mpegts,systemstream=(boolean)true,packetsize=(int)188\" "
        "! tee name=divisor "
        "divisor. ! queue ! filesink name=gravador sync=false "
        "divisor. ! queue ! tsdemux name=demux latency=200 "
        "queue name=fila ! h264parse ! avdec_h264 ! videoconvert ! autovideosink sync=false",
        porta);
    GError *erro = nullptr;
    GstElement *pipeline = gst_parse_launch(descricao, &erro);
    g_free(descricao);
    if (erro || !pipeline)
    {
        g_printerr("Erro ao montar receptor: %s\n", erro ? erro->message : "pipeline vazia");
        g_clear_error(&erro);
        if (pipeline)
            gst_object_unref(pipeline);
        return nullptr;
    }

    GstElement *gravador = gst_bin_get_by_name(GST_BIN(pipeline), "gravador");
    g_object_set(gravador, "location", arquivo, nullptr);
    gst_object_unref(gravador);

    GstElement *demux = gst_bin_get_by_name(GST_BIN(pipeline), "demux");
    GstElement *fila = gst_bin_get_by_name(GST_BIN(pipeline), "fila");
    g_object_set_data(G_OBJECT(demux), "fila-video", fila);
    g_signal_connect(demux, "pad-added", G_CALLBACK(ligar_pad_video),
                     const_cast<gchar *>("video/x-h264"));
    gst_object_unref(demux);
    gst_object_unref(fila);
    return pipeline;
}

/* Retorna 0 sem erro, 1 erro fatal, 2 janela de video fechada pelo usuario. */
static gint imprimir_erro(GstMessage *msg, const gchar *nome)
{
    GError *erro = nullptr;
    gchar *debug = nullptr;
    gst_message_parse_error(msg, &erro, &debug);
    const gboolean janela_fechada = erro && erro->domain == GST_RESOURCE_ERROR &&
        g_strrstr(erro->message, "window was closed") != nullptr;
    if (janela_fechada)
        g_print("A janela de video foi fechada; encerrando os pipelines e salvando o arquivo.\n");
    else
        g_printerr("Erro no %s (%s): %s\n", nome, GST_OBJECT_NAME(msg->src),
                   erro ? erro->message : "erro desconhecido");
    if (debug && !janela_fechada)
        g_printerr("Detalhe: %s\n", debug);
    g_clear_error(&erro);
    g_free(debug);
    gst_message_unref(msg);
    return janela_fechada ? 2 : 1;
}

static gint mostrar_erro(GstBus *bus, const gchar *nome)
{
    GstMessage *msg = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
    if (!msg)
        return 0;
    return imprimir_erro(msg, nome);
}

int main(int argc, char **argv)
{
    gst_init(&argc, &argv);
    const gchar *arquivo_video = argc > 1 ? argv[1] : nullptr;
    const gint porta = argc > 2 ? std::atoi(argv[2]) : 5000;
    const gint largura = argc > 3 ? std::atoi(argv[3]) : 640;
    const gint altura = argc > 4 ? std::atoi(argv[4]) : 360;
    const gint fps = argc > 5 ? std::atoi(argv[5]) : 25;
    const gint bitrate = argc > 6 ? std::atoi(argv[6]) : 500;
    const gchar *arquivo_saida = argc > 7 ? argv[7] : "gravacoes/recebido.ts";

    if (porta < 1 || porta > 65535 || largura < 16 || altura < 16 ||
        largura % 2 || altura % 2 || fps < 1 || fps > 120 || bitrate < 50)
    {
        g_printerr("Uso: %s [VIDEO] [PORTA] [LARGURA] [ALTURA] [FPS] [BITRATE_KBPS] [ARQUIVO.ts]\n",
                   argv[0]);
        return 1;
    }

    gchar *video_padrao = nullptr;
    if (!arquivo_video)
    {
        const gchar *candidatos[] = {
            "exemplo.webm",
            "exercicio-1/midia/exemplo.webm",
            "../exercicio-1/midia/exemplo.webm",
            nullptr};
        for (guint i = 0; candidatos[i] && !video_padrao; i++)
            if (g_file_test(candidatos[i], G_FILE_TEST_IS_REGULAR))
                video_padrao = g_strdup(candidatos[i]);
        arquivo_video = video_padrao;
    }
    if (!arquivo_video || !g_file_test(arquivo_video, G_FILE_TEST_IS_REGULAR))
    {
        g_printerr("Video nao encontrado. Informe o caminho como primeiro argumento.\n");
        g_free(video_padrao);
        return 1;
    }

    GError *erro = nullptr;
    gchar *uri = gst_filename_to_uri(arquivo_video, &erro);
    if (!uri)
    {
        g_printerr("Caminho do video invalido: %s\n", erro ? erro->message : "?");
        g_clear_error(&erro);
        g_free(video_padrao);
        return 1;
    }

    GstElement *receptor = montar_receptor(porta, arquivo_saida);
    GstElement *transmissor = montar_transmissor(uri, porta, largura, altura, fps, bitrate);
    g_free(uri);
    g_free(video_padrao);
    if (!receptor || !transmissor)
    {
        if (receptor)
            gst_object_unref(receptor);
        if (transmissor)
            gst_object_unref(transmissor);
        return 1;
    }

    signal(SIGINT, ao_interromper);
    if (gst_element_set_state(receptor, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
        g_printerr("Falha ao iniciar receptor. A porta %d pode estar em uso.\n", porta);
        gst_object_unref(receptor);
        gst_object_unref(transmissor);
        return 1;
    }
    g_usleep(300 * 1000);
    if (gst_element_set_state(transmissor, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
        g_printerr("Falha ao iniciar transmissor.\n");
        gst_element_set_state(receptor, GST_STATE_NULL);
        gst_object_unref(receptor);
        gst_object_unref(transmissor);
        return 1;
    }

    g_print("Reproduzindo e transmitindo para 127.0.0.1:%d (%dx%d, %d FPS, %d kbps).\n",
            porta, largura, altura, fps, bitrate);
    g_print("A gravacao sera salva em: %s\n", arquivo_saida);
    g_print("Ctrl+C encerra os dois pipelines e fecha o arquivo.\n");

    GstBus *bus_tx = gst_element_get_bus(transmissor);
    GstBus *bus_rx = gst_element_get_bus(receptor);
    gboolean fim = FALSE;
    gint resultado = 0;
    while (!fim && !interromper)
    {
        GstMessage *msg = gst_bus_timed_pop_filtered(
            bus_tx, 100 * GST_MSECOND,
            static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
        if (msg)
        {
            if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR)
            {
                const gint estado_erro = imprimir_erro(msg, "transmissor");
                if (estado_erro == 1)
                    resultado = 1;
                fim = TRUE;
            }
            else
            {
                g_print("Arquivo de origem terminou. Finalizando a gravacao...\n");
                gst_message_unref(msg);
                fim = TRUE;
            }
        }
        if (!fim)
        {
            const gint estado_erro = mostrar_erro(bus_rx, "receptor");
            if (estado_erro != 0)
            {
                if (estado_erro == 1)
                    resultado = 1;
                fim = TRUE;
            }
        }
    }

    gst_element_set_state(transmissor, GST_STATE_NULL);
    g_usleep(300 * 1000); /* deixa os ultimos datagramas chegarem ao receptor */
    gst_element_set_state(receptor, GST_STATE_NULL); /* descarrega e fecha filesink */
    gst_object_unref(bus_tx);
    gst_object_unref(bus_rx);
    gst_object_unref(transmissor);
    gst_object_unref(receptor);
    g_print("Arquivo fechado: %s\n", arquivo_saida);
    return resultado;
}
