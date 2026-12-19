// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Records 16-bit mono audio to a WAV file. Only what is heard is written, so
// the silence between calls takes no room.
#pragma once

#include <QDataStream>
#include <QFile>

namespace sdrint::ui {

class WavWriter {
public:
    ~WavWriter() { close(); }
    bool open(const QString& path, int rate)
    {
        close();
        m_file.setFileName(path);
        if (!m_file.open(QIODevice::WriteOnly))
            return false;
        m_rate = rate;
        m_bytes = 0;
        header();
        return true;
    }
    void write(const QByteArray& pcm)
    {
        if (m_file.isOpen() && m_bytes < 0xF0000000u)
            m_bytes += quint32(m_file.write(pcm));
    }
    bool isOpen() const { return m_file.isOpen(); }
    QString path() const { return m_file.fileName(); }
    double seconds() const { return m_rate > 0 ? m_bytes / 2.0 / m_rate : 0; }
    void close()
    {
        if (!m_file.isOpen())
            return;
        m_file.seek(0);
        header();
        m_file.close();
        if (m_bytes == 0)
            m_file.remove();
    }

private:
    void header()
    {
        QDataStream s(&m_file);
        s.setByteOrder(QDataStream::LittleEndian);
        s.writeRawData("RIFF", 4);
        s << quint32(36 + m_bytes);
        s.writeRawData("WAVEfmt ", 8);
        s << quint32(16) << quint16(1) << quint16(1) << quint32(m_rate) << quint32(m_rate * 2) << quint16(2) << quint16(16);
        s.writeRawData("data", 4);
        s << m_bytes;
    }
    QFile m_file;
    int m_rate = 32000;
    quint32 m_bytes = 0;
};

} // namespace sdrint::ui
